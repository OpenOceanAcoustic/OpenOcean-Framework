#pragma once
#include <deque>
#include <mutex>
#include <thread>

#include "openocean/app/openocean_engine.hpp"
#include "resources.hpp"
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
struct ProjectHandle {
    explicit ProjectHandle(project::ProjectWorkspace value)
        : workspace(std::move(value)), last_autosave_at(std::chrono::steady_clock::now()) {}
    mutable std::mutex mutex;
    project::ProjectWorkspace workspace;
    std::chrono::steady_clock::time_point last_autosave_at;
    std::size_t transactions_since_autosave = 0;
    bool autosave_healthy = true;
    std::string autosave_error;
};
}  // namespace openocean::app::engine
