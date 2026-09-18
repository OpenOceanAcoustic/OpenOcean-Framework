#include <algorithm>
#include <nlohmann/json.hpp>
#include <stdexcept>

#include "openocean/command/command_runtime.hpp"

namespace openocean::command {
namespace {
constexpr std::size_t kMaxArguments = 4096;
constexpr std::size_t kMaxArgumentBytes = 1024U * 1024U;
void require(bool condition, const char* message) {
    if (!condition) throw std::invalid_argument(message);
}
Status failure(const std::exception& error) {
    return Status::Error(ErrorCode::kInvalidArgument, error.what(), "command.arguments");
}
void validate(const std::vector<CommandArgument>& arguments) {
    require(arguments.size() <= kMaxArguments, "command argument count exceeds budget");
    std::size_t bytes = 0;
    for (const auto& argument : arguments) {
        require(argument.parts.size() <= kMaxArguments, "argument fragment count exceeds budget");
        for (const auto& part : argument.parts) {
            if (const auto* literal = std::get_if<LiteralArgument>(&part)) {
                require(literal->text.find('\0') == std::string::npos, "argument contains NUL");
                require(literal->text.size() <= kMaxArgumentBytes - bytes,
                        "argument text exceeds budget");
                bytes += literal->text.size();
            } else if (const auto* reference = std::get_if<StagingReference>(&part)) {
                require(*reference == StagingReference::kInputFile ||
                            *reference == StagingReference::kOutputFile ||
                            *reference == StagingReference::kDirectory,
                        "unknown staging reference");
            }
        }
    }
}
}  // namespace
void to_json(nlohmann::json& value, const CommandArgument& argument) {
    value = nlohmann::json::array();
    for (const auto& part : argument.parts) {
        if (const auto* literal = std::get_if<LiteralArgument>(&part))
            value.push_back({{"kind", "literal"}, {"text", literal->text}});
        else if (const auto* reference = std::get_if<InputReference>(&part))
            value.push_back({{"kind", "input"}, {"path", reference->path.to_json()}});
        else {
            switch (std::get<StagingReference>(part)) {
                case StagingReference::kInputFile:
                    value.push_back({{"kind", "input_file"}});
                    break;
                case StagingReference::kOutputFile:
                    value.push_back({{"kind", "output_file"}});
                    break;
                case StagingReference::kDirectory:
                    value.push_back({{"kind", "staging_directory"}});
                    break;
                default:
                    throw std::invalid_argument("unknown staging reference");
            }
        }
    }
}
void from_json(const nlohmann::json& value, CommandArgument& argument) {
    require(value.is_array() && value.size() <= kMaxArguments,
            "argument must be a bounded fragment array");
    CommandArgument decoded;
    for (const auto& part : value) {
        require(part.is_object(), "argument fragment must be an object");
        const auto kind = part.at("kind").get<std::string>();
        if (kind == "literal") {
            require(part.size() == 2, "unexpected literal argument field");
            decoded.parts.emplace_back(LiteralArgument{part.at("text").get<std::string>()});
        } else if (kind == "input") {
            require(part.size() == 2, "unexpected input reference field");
            auto path = core::FieldPath::from_json(part.at("path"));
            if (!path.ok()) throw std::invalid_argument(path.status().message());
            decoded.parts.emplace_back(InputReference{std::move(path).value()});
        } else {
            require(part.size() == 1, "unexpected staging reference field");
            if (kind == "input_file")
                decoded.parts.emplace_back(StagingReference::kInputFile);
            else if (kind == "output_file")
                decoded.parts.emplace_back(StagingReference::kOutputFile);
            else if (kind == "staging_directory")
                decoded.parts.emplace_back(StagingReference::kDirectory);
            else
                throw std::invalid_argument("unknown command argument kind");
        }
    }
    validate({decoded});
    argument = std::move(decoded);
}
Result<std::vector<CommandArgument>> parse_legacy_command_arguments(
    const std::vector<std::string>& arguments) try {
    require(arguments.size() <= kMaxArguments, "command argument count exceeds budget");
    std::vector<CommandArgument> result;
    for (const auto& text : arguments) {
        require(text.size() <= kMaxArgumentBytes, "argument exceeds text budget");
        CommandArgument argument;
        std::size_t begin = 0, literal = 0;
        while (begin < text.size()) {
            const auto start = text.find('{', begin);
            if (start == std::string::npos) break;
            const auto end = text.find('}', start);
            const bool input_path = text.compare(start, 9, "{payload.") == 0;
            if (end == std::string::npos) {
                require(!input_path, "unterminated legacy payload argument token");
                break;
            }
            const auto token = text.substr(start, end - start + 1);
            std::optional<ArgumentPart> part;
            if (token == "{input}")
                part = StagingReference::kInputFile;
            else if (token == "{output}")
                part = StagingReference::kOutputFile;
            else if (token == "{staging}")
                part = StagingReference::kDirectory;
            else if (input_path) {
                auto path = core::FieldPath::parse_legacy_dot(
                    std::string_view(text).substr(start + 9, end - start - 9));
                if (!path.ok()) throw std::invalid_argument(path.status().message());
                require(!path.value().empty(), "legacy payload path is empty");
                part = InputReference{std::move(path).value()};
            }
            if (part) {
                if (start > literal)
                    argument.parts.emplace_back(
                        LiteralArgument{text.substr(literal, start - literal)});
                argument.parts.push_back(std::move(*part));
                literal = end + 1;
            }
            begin = part ? end + 1 : start + 1;
        }
        if (literal < text.size() || argument.parts.empty())
            argument.parts.emplace_back(LiteralArgument{text.substr(literal)});
        result.push_back(std::move(argument));
    }
    validate(result);
    return Result<std::vector<CommandArgument>>::Ok(std::move(result));
} catch (const std::exception& error) {
    return Result<std::vector<CommandArgument>>::Error(failure(error));
}
Result<CommandSpec> prepare_command_spec(const CommandSpec& spec) try {
    auto status = validate_command_spec(spec);
    if (!status.ok()) return Result<CommandSpec>::Error(status);
    require(!spec.argument_templates || spec.arguments.empty(),
            "legacy and structured arguments cannot coexist");
    CommandSpec prepared = spec;
    if (!prepared.argument_templates) {
        auto arguments = parse_legacy_command_arguments(spec.arguments);
        if (!arguments.ok()) return Result<CommandSpec>::Error(arguments.status());
        prepared.argument_templates = std::move(arguments).value();
        prepared.arguments.clear();
    }
    validate(*prepared.argument_templates);
    return Result<CommandSpec>::Ok(std::move(prepared));
} catch (const std::exception& error) {
    return Result<CommandSpec>::Error(failure(error));
}
Result<std::vector<std::string>> expand_command_arguments(
    const std::vector<CommandArgument>& arguments, const StagingArea& area,
    const nlohmann::json& input) try {
    validate(arguments);
    std::vector<std::string> result;
    std::size_t bytes = 0;
    for (const auto& argument : arguments) {
        std::string expanded;
        for (const auto& part : argument.parts) {
            std::string value;
            if (const auto* literal = std::get_if<LiteralArgument>(&part))
                value = literal->text;
            else if (const auto* reference = std::get_if<InputReference>(&part)) {
                auto field = reference->path.read(input);
                if (!field.ok()) return Result<std::vector<std::string>>::Error(field.status());
                require(field.value().is_primitive(), "input argument must reference a scalar");
                value = field.value().is_string() ? field.value().get<std::string>()
                                                  : field.value().dump();
            } else {
                switch (std::get<StagingReference>(part)) {
                    case StagingReference::kInputFile:
                        value = area.input_path.string();
                        break;
                    case StagingReference::kOutputFile:
                        value = area.output_path.string();
                        break;
                    case StagingReference::kDirectory:
                        value = area.directory.string();
                        break;
                }
            }
            require(value.find('\0') == std::string::npos, "expanded argument contains NUL");
            require(value.size() <= kMaxArgumentBytes - bytes, "expanded argv exceeds byte budget");
            bytes += value.size();
            expanded += value;
        }
        result.push_back(std::move(expanded));
    }
    return Result<std::vector<std::string>>::Ok(std::move(result));
} catch (const std::exception& error) {
    return Result<std::vector<std::string>>::Error(failure(error));
}
}  // namespace openocean::command
