#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "openocean/base/result.hpp"
#include "openocean/hashing/digest.hpp"
#include "openocean/runtime/runtime_addresses.hpp"
#include "openocean/simulation/scheduler.hpp"

namespace openocean::runtime {
class RunContext;
}

namespace openocean::simulation {

struct StateCheckpointPayload {
    static constexpr std::size_t kDefaultMaxBytes = 64 * 1024;

    std::string schema_id;
    std::uint32_t schema_version = 0;
    std::vector<std::uint8_t> bytes;
    hashing::Digest digest;

    [[nodiscard]] Status validate(std::size_t max_bytes = kDefaultMaxBytes) const;
};

struct ActivationResult {
    std::vector<SimulationEvent> emitted_events;
    std::string output_digest;
    hashing::Digest state_digest;
};

class StatefulExecutor {
public:
    virtual ~StatefulExecutor() = default;
    [[nodiscard]] virtual Result<ActivationResult> activate(const SimulationEvent& event,
                                                            runtime::RunContext& context) = 0;
    [[nodiscard]] virtual hashing::Digest state_digest() const = 0;
    [[nodiscard]] virtual Result<StateCheckpointPayload> checkpoint() const = 0;
    [[nodiscard]] virtual Status restore(const StateCheckpointPayload& payload) = 0;
    [[nodiscard]] virtual Status finalize() = 0;
};

class StatefulExecutorFactoryRegistry {
public:
    using Factory = std::function<std::unique_ptr<StatefulExecutor>()>;

    [[nodiscard]] Status register_factory(std::string manifest_node_id, Factory factory);
    [[nodiscard]] Status register_factory(runtime::ExecutorKey key, Factory factory);
    [[nodiscard]] Result<std::unique_ptr<StatefulExecutor>> create(
        const runtime::ExecutorKey& key) const;
    [[nodiscard]] Result<std::unique_ptr<StatefulExecutor>> create(
        const std::string& manifest_node_id) const;

private:
    std::unordered_map<runtime::ExecutorKey, Factory> factories_;
};

}  // namespace openocean::simulation
