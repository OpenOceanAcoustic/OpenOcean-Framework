#pragma once
#include "openocean/app/openocean_engine.hpp"
#include "resources.hpp"
#include <deque>
#include <mutex>
#include <thread>
namespace openocean::app::engine {
namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
struct ProjectBinding {
    std::string project_id;
    project::AssetId asset_id;
    std::uint64_t loaded_revision = 0;
    std::string loaded_digest;
};
struct SessionState {
    SessionSummary summary;
    blueprint::BlueprintDocument document;
    std::optional<ProjectBinding> project_binding;
    bool transaction_in_progress = false;
};
}  // namespace openocean::app::engine
