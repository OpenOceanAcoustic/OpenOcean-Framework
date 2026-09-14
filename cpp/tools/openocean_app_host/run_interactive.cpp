#include "host_internal.hpp"
#include "openocean/io/json.hpp"

namespace openocean::app_host {

int run_interactive(const InteractiveOptions& options) {
    openocean::app::OpenOceanEngine engine(
        engine_config(options.workspace_root, options.plugin_store_root));

    std::string line;
    while (std::cin.good()) {
        line.clear();
        bool overflow = false;
        char byte{};
        while (std::cin.get(byte)) {
            if (byte == '\n') break;
            if (line.size() == kMaxScenarioBytes) {
                overflow = true;
                break;
            }
            line.push_back(byte);
        }
        if (line.empty() && !overflow) continue;
        Json response;
        if (overflow) {
            response = interactive_failure(
                "", "",
                host_status(openocean::ErrorCode::kResourceExhausted,
                            "interactive request line is too large", "stdin",
                            "Keep each NDJSON command within the supported size limit."));
            std::cout << response.dump() << "\n" << std::flush;
            // Do not drain an attacker-controlled unterminated stream forever.
            // Engine destruction cancels and drains owned runs on this failure exit.
            return 2;
        }

        auto decoded = io::parse_json(line, io::JsonParseOptions{.max_bytes = kMaxScenarioBytes});
        Json request = decoded.ok() ? Json(decoded.value()) : Json();
        if (!request.is_object()) {
            response = interactive_failure("", "",
                                           host_status(openocean::ErrorCode::kJsonSyntax,
                                                       "interactive request must be a JSON object",
                                                       "stdin", "Send one JSON object per line."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }

        if ((request.contains("id") && !request["id"].is_string()) ||
            (request.contains("command") && !request["command"].is_string())) {
            response = interactive_failure(
                "", "",
                host_status(
                    openocean::ErrorCode::kTypeMismatch,
                    "interactive id and command must be strings", "request",
                    "Send a string request id and command; the current host remains available."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }
        const auto id = request.value("id", std::string{});
        const auto command = request.value("command", std::string{});
        if (id.empty()) {
            response = interactive_failure(
                "", command,
                host_status(openocean::ErrorCode::kFieldMissing, "interactive request requires id",
                            "id", "Provide a non-empty string request id."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }
        if (command.empty()) {
            response =
                interactive_failure(id, "",
                                    host_status(openocean::ErrorCode::kFieldMissing,
                                                "interactive request requires command", "command",
                                                "Provide a supported host command."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }

        if (command == "ping") {
            response =
                interactive_success(id, command,
                                    Json{{"host", "openocean_app_host"},
                                         {"mode", "interactive"},
                                         {"version", openocean::library_version().to_string()}});
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }
        if (command == "shutdown") {
            response = interactive_success(id, command, Json{{"shutdown", true}});
            std::cout << response.dump() << "\n" << std::flush;
            return 0;
        }

        std::optional<Json> command_result;
        try {
            command_result = execute_command(engine, options.workspace_root, request);
        } catch (const Json::exception& error) {
            response = interactive_failure(
                id, command,
                host_status(openocean::ErrorCode::kTypeMismatch, error.what(), "request",
                            "Correct the field types and retry this request."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        } catch (const std::exception& error) {
            response = interactive_failure(
                id, command,
                host_status(openocean::ErrorCode::kInternal, error.what(), "command",
                            "Inspect this command failure; it was not reported as success."));
            std::cout << response.dump() << "\n" << std::flush;
            continue;
        }
        if (!command_result.has_value()) {
            response = interactive_failure(
                id, command,
                host_status(openocean::ErrorCode::kInternal,
                            "interactive command produced no response", "command",
                            "Report this host bug with the command payload."));
        } else {
            response = interactive_response(id, command, std::move(*command_result));
        }
        std::cout << response.dump() << "\n" << std::flush;
    }
    return 0;
}

}  // namespace openocean::app_host
