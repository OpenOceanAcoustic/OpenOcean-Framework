#pragma once
#include <nlohmann/json.hpp>

#include "openocean/app/openocean_engine.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/resource/failure_artifact_materializer.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
[[nodiscard]] Status app_status(ErrorCode code, std::string message, std::string field_path,
                                std::string suggestion);
[[nodiscard]] bool valid_id(std::string_view id) noexcept;
[[nodiscard]] bool running(SessionLifecycle lifecycle) noexcept;
[[nodiscard]] std::string event_type(runtime::ExecutionEvent::Type type);
[[nodiscard]] SessionLifecycle lifecycle_from_result(const api::RunnerResult& result) noexcept;
[[nodiscard]] std::string make_run_id(std::string_view session_id);
[[nodiscard]] api::RunnerResult invalid_runner_result(std::string message, std::string field_path);
}  // namespace openocean::app::engine
