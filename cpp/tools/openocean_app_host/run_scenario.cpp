#include "host_internal.hpp"
#include "openocean/io/json.hpp"

namespace openocean::app_host {

int run_scenario(const ScenarioOptions& options) {
    auto text = read_text_limited(options.scenario_path, "scenario");
    if (text.is_error()) {
        std::cout << Json{{"ok", false}, {"status", status_json(text.status())}}.dump() << "\n";
        return 2;
    }

    auto decoded =
        io::parse_json(text.value(), io::JsonParseOptions{.max_bytes = kMaxScenarioBytes});
    Json scenario = decoded.ok() ? Json(decoded.value()) : Json();
    if (!scenario.is_object() || !scenario.contains("commands") ||
        !scenario.at("commands").is_array()) {
        auto status = host_status(openocean::ErrorCode::kJsonSyntax,
                                  "scenario JSON must contain commands array", "commands",
                                  "Use {\"commands\":[...]}.");
        std::cout << Json{{"ok", false}, {"status", status_json(status)}}.dump() << "\n";
        return 2;
    }

    auto output_parent = ensure_output_parent(options.output_path);
    if (!output_parent.ok()) {
        std::cout << Json{{"ok", false}, {"status", status_json(output_parent)}}.dump() << "\n";
        return 2;
    }

    openocean::app::OpenOceanEngine engine(
        engine_config(options.workspace_root, options.plugin_store_root));
    Json result;
    result["ok"] = true;
    result["host"] = "openocean_app_host";
    result["workspace_root"] = options.workspace_root.string();
    result["plugin_store_root"] =
        (options.plugin_store_root.empty() ? options.workspace_root / "plugin_store"
                                           : options.plugin_store_root)
            .string();
    result["commands"] = Json::array();

    std::size_t index = 0;
    for (const auto& command : scenario.at("commands")) {
        auto command_result = execute_command(engine, options.workspace_root, command);
        if (!command_result.has_value()) continue;
        (*command_result)["index"] = index;
        const auto command_ok = command_result->value("ok", false);
        result["commands"].push_back(*command_result);
        if (!command_ok) {
            result["ok"] = false;
            result["failed_index"] = index;
            break;
        }
        ++index;
    }

    auto write_status = write_text(options.output_path, result.dump(2));
    if (!write_status.ok()) {
        std::cout << Json{{"ok", false}, {"status", status_json(write_status)}}.dump() << "\n";
        return 2;
    }
    std::cout << Json{
        {"ok", result.value("ok", false)},
        {"output_path", options.output_path.string()},
    }.dump() << "\n";
    return result.value("ok", false) ? 0 : 2;
}

}  // namespace openocean::app_host
