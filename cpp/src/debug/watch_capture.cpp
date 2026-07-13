#include "openocean/debug/watch_capture.hpp"

#include "openocean/hashing/hash_builder.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>

namespace openocean::debug {
namespace {

Status watch_error(std::string message, std::string field = {}) {
    return Status::Error(ErrorCode::kInvalidArgument, std::move(message),
                         "debug.watch", {}, {}, std::move(field),
                         "Use a declared schema field path.");
}

const compiler::PlanPinContract* find_pin(
    const std::vector<compiler::PlanPinContract>& pins, std::string_view id) {
    const auto found = std::find_if(pins.begin(), pins.end(),
                                    [&](const auto& pin) { return pin.pin_id == id; });
    return found == pins.end() ? nullptr : &*found;
}

Result<std::string> select_json_field(const runtime::RunContext::DataPayload& bytes,
                                      std::string_view path) {
    try {
        nlohmann::json value = nlohmann::json::parse(
            std::string(bytes.begin(), bytes.end()));
        std::size_t start = 0;
        while (start < path.size()) {
            const auto end = path.find('.', start);
            const auto segment = path.substr(start, end == std::string_view::npos
                ? path.size() - start : end - start);
            if (segment.empty() || !value.is_object() || !value.contains(std::string(segment)))
                return Result<std::string>::Error(
                    watch_error("debug watch field path does not resolve through JSON objects",
                                std::string(path)));
            value = value.at(std::string(segment));
            if (end == std::string_view::npos) break;
            start = end + 1;
        }
        return Result<std::string>::Ok(value.dump());
    } catch (const std::exception&) {
        return Result<std::string>::Error(
            watch_error("debug watch payload is not valid JSON", std::string(path)));
    }
}

}  // namespace

Status capture_node_watches(const compiler::PlanNode& node,
                            DebugBoundaryKind boundary,
                            runtime::RunContext& context,
                            DebugController& controller) {
    const auto config = controller.config();
    std::vector<DebugWatchValue> captured;
    for (const auto& watch : config.watches) {
        if (!watch.node_id.empty() && watch.node_id != node.node_id) continue;
        const bool input = watch.kind == DebugWatchKind::kNodeInput ||
                           watch.kind == DebugWatchKind::kCallableParameter;
        const bool output = watch.kind == DebugWatchKind::kNodeOutput ||
                            watch.kind == DebugWatchKind::kCallableReturn;
        if ((input && boundary != DebugBoundaryKind::kBeforeNode) ||
            (output && boundary != DebugBoundaryKind::kAfterNode) || (!input && !output)) continue;
        const auto* pin = find_pin(input ? node.inputs : node.outputs, watch.pin_id);
        if (pin == nullptr) return watch_error("debug watch references an unknown pin", watch.pin_id);
        if (!context.has_data(node.node_id, pin->pin_id, pin->schema_id, pin->type_id)) continue;
        const auto bytes = context.get_data(node.node_id, pin->pin_id, pin->schema_id, pin->type_id);
        std::string rendered(bytes.begin(), bytes.end());
        if (!watch.field_path.empty()) {
            auto selected = select_json_field(bytes, watch.field_path);
            if (!selected.ok()) return selected.status();
            rendered = std::move(selected).value();
        }
        hashing::HashBuilder digest;
        digest.update(rendered);
        DebugWatchValue value;
        value.watch_id = watch.watch_id;
        value.type_id = pin->type_id;
        value.schema_id = pin->schema_id;
        value.bytes = rendered.size();
        value.digest = digest.finalize().to_hex();
        value.truncated = rendered.size() > config.max_watch_preview_bytes;
        value.preview = rendered.substr(0, config.max_watch_preview_bytes);
        if (pin->type_id.find("artifact") != std::string::npos) {
            value.attributes.emplace("representation", "artifact_descriptor");
        }
        captured.push_back(std::move(value));
    }
    controller.set_watch_values(std::move(captured));
    return Status::Ok();
}

Status capture_event_watches(std::string_view interface_asset_id,
                             std::string_view method_id,
                             const runtime::RunContext::DataPayload& payload,
                             DebugController& controller) {
    const auto config = controller.config();
    std::vector<DebugWatchValue> captured;
    for (const auto& watch : config.watches) {
        if (watch.kind != DebugWatchKind::kEventPayload ||
            watch.interface_asset_id != interface_asset_id ||
            watch.method_id != method_id) {
            continue;
        }
        std::string rendered(payload.begin(), payload.end());
        if (!watch.field_path.empty()) {
            auto selected = select_json_field(payload, watch.field_path);
            if (!selected.ok()) return selected.status();
            rendered = std::move(selected).value();
        }
        hashing::HashBuilder digest;
        digest.update(rendered);
        DebugWatchValue value;
        value.watch_id = watch.watch_id;
        value.type_id = "openocean.simulation.event_payload";
        value.schema_id = std::string(interface_asset_id) + ":" +
                          std::string(method_id);
        value.bytes = rendered.size();
        value.digest = digest.finalize().to_hex();
        value.truncated = rendered.size() > config.max_watch_preview_bytes;
        value.preview = rendered.substr(0, config.max_watch_preview_bytes);
        value.attributes.emplace("representation", "event_payload");
        captured.push_back(std::move(value));
    }
    controller.set_watch_values(std::move(captured));
    return Status::Ok();
}

}  // namespace openocean::debug
