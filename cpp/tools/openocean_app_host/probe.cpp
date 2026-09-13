#include "host_internal.hpp"

namespace openocean::app_host {

int probe(const ProbeOptions& options) {
    openocean::app::OpenOceanEngine engine(
        engine_config(options.workspace_root, options.plugin_store_root));

    Json out;
    out["ok"] = true;
    out["host"] = "openocean_app_host";
    out["version"] = openocean::library_version().to_string();
    out["workspace_root"] = options.workspace_root.string();
    out["plugin_store_root"] = options.plugin_store_root.string();
    out["sessions"] = Json::array();
    for (const auto& session : engine.list_sessions()) {
        out["sessions"].push_back(session_json(session));
    }

    auto plugins = engine.list_plugins();
    out["packages"] = Json::array();
    if (plugins.ok()) {
        for (const auto& plugin : plugins.value()) {
            out["packages"].push_back(plugin_entry_json(plugin));
        }
        out["package_count"] = plugins.value().size();
    } else if (plugins.status().code() == openocean::ErrorCode::kFileNotFound) {
        out["package_count"] = 0;
        out["plugin_store_status"] = status_json(plugins.status());
    } else {
        out["ok"] = false;
        out["status"] = status_json(plugins.status());
        std::cout << out.dump() << "\n";
        return 2;
    }

    std::cout << out.dump() << "\n";
    return 0;
}

}  // namespace openocean::app_host
