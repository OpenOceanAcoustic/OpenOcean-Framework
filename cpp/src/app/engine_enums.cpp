#include "engine/diagnostics.hpp"
#include "openocean/app/openocean_engine.hpp"
namespace openocean::app {
using engine::app_status;
std::string_view to_string(SessionLifecycle lifecycle) noexcept {
    switch (lifecycle) {
        case SessionLifecycle::kIdle:
            return "idle";
        case SessionLifecycle::kRunning:
            return "running";
        case SessionLifecycle::kPausing:
            return "pausing";
        case SessionLifecycle::kPaused:
            return "paused";
        case SessionLifecycle::kCompleted:
            return "completed";
        case SessionLifecycle::kFailed:
            return "failed";
        case SessionLifecycle::kCancelled:
            return "cancelled";
    }
    return "idle";
}

std::string_view to_string(SocketDirection direction) noexcept {
    switch (direction) {
        case SocketDirection::kInput:
            return "input";
        case SocketDirection::kOutput:
            return "output";
    }
    return "input";
}

std::string_view to_string(SocketValueKind kind) noexcept {
    switch (kind) {
        case SocketValueKind::kAuto:
            return "auto";
        case SocketValueKind::kNumber:
            return "number";
        case SocketValueKind::kString:
            return "string";
        case SocketValueKind::kBool:
            return "bool";
        case SocketValueKind::kEnum:
            return "enum";
        case SocketValueKind::kJson:
            return "json";
        case SocketValueKind::kArray:
            return "array";
        case SocketValueKind::kFilePath:
            return "file_path";
    }
    return "auto";
}

std::string_view to_string(SocketSinkKind kind) noexcept {
    switch (kind) {
        case SocketSinkKind::kSaveJson:
            return "save_json";
        case SocketSinkKind::kSaveArtifact:
            return "save_artifact";
        case SocketSinkKind::kPlotPreview:
            return "plot_preview";
    }
    return "save_json";
}

Result<SocketValueKind> socket_value_kind_from_string(std::string_view text) noexcept {
    if (text == "auto") return Result<SocketValueKind>::Ok(SocketValueKind::kAuto);
    if (text == "number") return Result<SocketValueKind>::Ok(SocketValueKind::kNumber);
    if (text == "string") return Result<SocketValueKind>::Ok(SocketValueKind::kString);
    if (text == "bool") return Result<SocketValueKind>::Ok(SocketValueKind::kBool);
    if (text == "enum") return Result<SocketValueKind>::Ok(SocketValueKind::kEnum);
    if (text == "json") return Result<SocketValueKind>::Ok(SocketValueKind::kJson);
    if (text == "array") return Result<SocketValueKind>::Ok(SocketValueKind::kArray);
    if (text == "file_path" || text == "filepath")
        return Result<SocketValueKind>::Ok(SocketValueKind::kFilePath);
    return Result<SocketValueKind>::Error(app_status(ErrorCode::kInvalidArgument,
                                                     "unknown socket control kind", "control_kind",
                                                     "Choose a declared control kind or auto."));
}

Result<SocketSinkKind> socket_sink_kind_from_string(std::string_view text) noexcept {
    if (text == "save_json") return Result<SocketSinkKind>::Ok(SocketSinkKind::kSaveJson);
    if (text == "save_artifact") return Result<SocketSinkKind>::Ok(SocketSinkKind::kSaveArtifact);
    if (text == "plot_preview") return Result<SocketSinkKind>::Ok(SocketSinkKind::kPlotPreview);
    return Result<SocketSinkKind>::Error(
        app_status(ErrorCode::kInvalidArgument, "unknown socket sink kind", "sink_kind",
                   "Choose save_json, save_artifact or plot_preview."));
}
}  // namespace openocean::app
