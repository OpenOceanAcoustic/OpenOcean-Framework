#include "openocean/simulation/stateful_executor.hpp"

#include <utility>

#include "openocean/hashing/hash_builder.hpp"

namespace openocean::simulation {
namespace {

bool invalid_text(const std::string& value, std::size_t max_size = 256) {
    return value.empty() || value.size() > max_size || value.find('\0') != std::string::npos;
}

Status invalid(std::string message) {
    return Status::Error(ErrorCode::kInvalidArgument, std::move(message), "simulation");
}

hashing::Digest digest_of(const std::vector<std::uint8_t>& bytes) {
    hashing::HashBuilder builder;
    builder.update(bytes.data(), bytes.size());
    return builder.finalize();
}

}  // namespace

Status StateCheckpointPayload::validate(std::size_t max_bytes) const {
    if (invalid_text(schema_id)) return invalid("checkpoint state schema id is invalid");
    if (schema_version == 0) return invalid("checkpoint state schema version must be positive");
    if (bytes.empty()) return invalid("checkpoint state bytes are empty");
    if (bytes.size() > max_bytes)
        return Status::Error(ErrorCode::kResourceExhausted, "checkpoint state exceeds byte limit",
                             "simulation");
    if (digest_of(bytes) != digest) return invalid("checkpoint state digest mismatch");
    return Status::Ok();
}

Status StatefulExecutorFactoryRegistry::register_factory(std::string manifest_node_id,
                                                         Factory factory) {
    if (invalid_text(manifest_node_id)) return invalid("manifest node id is invalid");
    return register_factory(runtime::ExecutorKey::builtin(std::move(manifest_node_id)),
                            std::move(factory));
}

Status StatefulExecutorFactoryRegistry::register_factory(runtime::ExecutorKey key,
                                                         Factory factory) {
    if (!key.valid()) return invalid("stateful executor identity is incomplete");
    if (!factory) return invalid("stateful executor factory is null");
    if (factories_.contains(key)) return invalid("stateful executor factory is duplicate");
    factories_.emplace(std::move(key), std::move(factory));
    return Status::Ok();
}

Result<std::unique_ptr<StatefulExecutor>> StatefulExecutorFactoryRegistry::create(
    const std::string& manifest_node_id) const {
    if (invalid_text(manifest_node_id))
        return Result<std::unique_ptr<StatefulExecutor>>::Error(
            invalid("manifest node id is invalid"));
    return create(runtime::ExecutorKey::builtin(manifest_node_id));
}

Result<std::unique_ptr<StatefulExecutor>> StatefulExecutorFactoryRegistry::create(
    const runtime::ExecutorKey& key) const {
    if (!key.valid())
        return Result<std::unique_ptr<StatefulExecutor>>::Error(
            invalid("stateful executor identity is incomplete"));
    auto found = factories_.find(key);
    if (found == factories_.end() && !key.manifest_node_id.empty())
        found = factories_.find(runtime::ExecutorKey::builtin(key.manifest_node_id.value()));
    if (found == factories_.end())
        return Result<std::unique_ptr<StatefulExecutor>>::Error(
            ErrorCode::kPluginNotFound, "stateful executor factory is not registered");
    auto instance = found->second();
    if (!instance)
        return Result<std::unique_ptr<StatefulExecutor>>::Error(
            ErrorCode::kPluginError, "stateful executor factory returned null");
    return Result<std::unique_ptr<StatefulExecutor>>::Ok(std::move(instance));
}

}  // namespace openocean::simulation
