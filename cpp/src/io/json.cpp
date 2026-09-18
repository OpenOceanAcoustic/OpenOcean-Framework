#include "openocean/io/json.hpp"

#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <vector>
namespace openocean::io {
namespace {
using Json = nlohmann::json;
void require(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}
struct Frame {
    Json value;
    std::string key;
    std::unordered_set<std::string> keys;
};
class JsonSax final : public nlohmann::json_sax<Json> {
public:
    explicit JsonSax(JsonParseOptions opts) : options(opts) {}
    Json result;
    std::string error;
    bool null() override { return add(nullptr); }
    bool boolean(bool value) override { return add(value); }
    bool number_integer(number_integer_t value) override { return add(value); }
    bool number_unsigned(number_unsigned_t value) override {
        if (options.numeric_policy == JsonNumericPolicy::kSignedOnly) {
            require(value <= static_cast<std::uint64_t>(INT64_MAX),
                    "JSON integer outside int64 range");
            return add(static_cast<std::int64_t>(value));
        }
        return add(value);
    }
    bool number_float(number_float_t value, const string_t& token) override {
        require(token.find_first_of(".eE") != std::string::npos, "JSON integer overflow");
        double checked = 0;
        auto number = std::from_chars(token.data(), token.data() + token.size(), checked);
        require(number.ec == std::errc{} && number.ptr == token.data() + token.size(),
                "JSON float outside representable range");
        require(std::isfinite(value), "JSON number is not finite");
        return add(value);
    }
    bool string(string_t& value) override { return add(value); }
    bool binary(binary_t&) override { return false; }
    bool start_object(std::size_t) override { return start(Json::object()); }
    bool start_array(std::size_t) override { return start(Json::array()); }
    bool key(string_t& value) override {
        count();
        require(stack.back().keys.insert(value).second, "Duplicate JSON object member");
        stack.back().key = value;
        return true;
    }
    bool end_object() override { return end(); }
    bool end_array() override { return end(); }
    bool parse_error(std::size_t, const std::string&,
                     const nlohmann::detail::exception& e) override {
        error = e.what();
        return false;
    }

private:
    JsonParseOptions options;
    std::vector<Frame> stack;
    std::size_t nodes = 0;
    void count() { require(++nodes <= options.max_nodes, "JSON node budget exceeded"); }
    bool start(Json value) {
        count();
        require(stack.size() < options.max_depth, "JSON depth budget exceeded");
        stack.push_back({std::move(value), {}, {}});
        return true;
    }
    bool end() {
        auto value = std::move(stack.back().value);
        stack.pop_back();
        return attach(std::move(value));
    }
    bool add(Json value) {
        count();
        return attach(std::move(value));
    }
    bool attach(Json value) {
        if (stack.empty())
            result = std::move(value);
        else if (stack.back().value.is_array())
            stack.back().value.push_back(std::move(value));
        else
            stack.back().value[stack.back().key] = std::move(value);
        return true;
    }
};
Status failure(const std::exception& e) {
    return Status::Error(ErrorCode::kParseError, e.what(), "io/json", {}, {}, "json",
                         "Provide bounded JSON with unique keys and representable finite numbers.");
}
}  // namespace
Result<Json> parse_json(std::string_view bytes, JsonParseOptions options) try {
    require(options.max_bytes > 0 && options.max_depth > 0 && options.max_nodes > 0,
            "JSON budgets must be positive");
    require(bytes.size() <= options.max_bytes, "JSON byte budget exceeded");
    JsonSax sax(options);
    const bool parsed = Json::sax_parse(bytes, &sax);
    require(parsed, sax.error.empty() ? "Invalid JSON" : sax.error.c_str());
    return Result<Json>::Ok(std::move(sax.result));
} catch (const std::exception& e) {
    return Result<Json>::Error(failure(e));
}
Json parse_json_or_throw(std::string_view bytes, JsonParseOptions options) {
    auto parsed = parse_json(bytes, options);
    if (!parsed.ok()) throw std::invalid_argument(parsed.status().message());
    return std::move(parsed).value();
}
Status validate_json(const Json& root, JsonParseOptions options) try {
    require(options.max_bytes > 0 && options.max_depth > 0 && options.max_nodes > 0,
            "JSON budgets must be positive");
    std::vector<std::pair<const Json*, std::size_t>> pending{{&root, 0}};
    std::size_t nodes = 0, bytes = 0;
    while (!pending.empty()) {
        auto [value, depth] = pending.back();
        pending.pop_back();
        require(++nodes <= options.max_nodes, "JSON node budget exceeded");
        if (value->is_structured()) {
            require(depth < options.max_depth, "JSON depth budget exceeded");
            for (auto it = value->begin(); it != value->end(); ++it) {
                if (value->is_object()) {
                    bytes += it.key().size();
                    require(++nodes <= options.max_nodes, "JSON node budget exceeded");
                }
                require(nodes + pending.size() < options.max_nodes, "JSON node budget exceeded");
                pending.emplace_back(&it.value(), depth + 1);
            }
        } else if (value->is_string())
            bytes += value->get_ref<const std::string&>().size();
        else if (value->is_number_float())
            require(std::isfinite(value->get<double>()), "JSON number is not finite");
        else if (value->is_number_unsigned() &&
                 options.numeric_policy == JsonNumericPolicy::kSignedOnly)
            require(value->get<std::uint64_t>() <= static_cast<std::uint64_t>(INT64_MAX),
                    "JSON integer outside int64 range");
        else
            require(!value->is_binary() && !value->is_discarded(), "Unsupported JSON value");
        require(bytes <= options.max_bytes, "JSON string budget exceeded");
    }
    return Status::Ok();
} catch (const std::exception& e) {
    return failure(e);
}
}  // namespace openocean::io
