#include "openocean/process/plugin_data_plane.hpp"

#include "openocean/cache/fingerprint.hpp"

#include <cstdint>
#include <utility>

namespace openocean::process {

namespace {

void add_error(contracts::ContractValidationResult& result,
               std::string code,
               std::string message,
               std::string field_path,
               std::string suggestion = {}) {
    result.add_error(std::move(code),
                     std::move(message),
                     std::move(field_path),
                     std::move(suggestion));
}

void merge_prefixed(std::map<std::string, std::string>& target,
                    const std::map<std::string, std::string>& source) {
    for (const auto& [key, value] : source) {
        if (!key.empty()) target[key] = value;
    }
}

void feed_worker_facts(cache::FingerprintBuilder& builder,
                       const ProcessPoolKey& key) {
    builder.feed_param("worker.plugin_id", key.plugin_id);
    builder.feed_param("worker.plugin_version", key.plugin_version);
    builder.feed_param("worker.abi_version", key.abi_version);
    builder.feed_param("worker.manifest_node_id", key.manifest_node_id);
    builder.feed_param("worker.cache_identity", key.cache_identity);
    builder.feed_param("worker.executable_digest", key.executable_digest);
    builder.feed_param("worker.protocol_version", key.protocol_version);
    builder.feed_param("worker.environment_fingerprint", key.environment_fingerprint);
    builder.feed_param("worker.generation", static_cast<std::int64_t>(key.generation));
}

void feed_envelope_facts(cache::FingerprintBuilder& builder,
                         std::string_view prefix,
                         const wire::PayloadEnvelope& envelope) {
    const std::string p(prefix);
    builder.feed_param(p + ".stable_abi_version", envelope.stable_abi_version);
    builder.feed_param(p + ".encoding", envelope.encoding);
    builder.feed_param(p + ".schema_id", envelope.schema_id);
    builder.feed_param(p + ".schema_version", envelope.schema_version);
    builder.feed_param(p + ".message_name", envelope.message_name);
    builder.feed_param(p + ".interface_hash", envelope.interface_hash);
    builder.feed_param(p + ".payload_digest", envelope.payload_digest);
    builder.feed_param(p + ".transport", envelope.transport);
}

void merge_worker_attributes(std::map<std::string, std::string>& attrs,
                             const ProcessPoolKey& key) {
    attrs["data_plane.worker.plugin_id"] = key.plugin_id;
    attrs["data_plane.worker.plugin_version"] = key.plugin_version;
    attrs["data_plane.worker.abi_version"] = key.abi_version;
    attrs["data_plane.worker.manifest_node_id"] = key.manifest_node_id;
    attrs["data_plane.worker.cache_identity"] = key.cache_identity;
    attrs["data_plane.worker.executable_digest"] = key.executable_digest;
    attrs["data_plane.worker.protocol"] = key.protocol_version;
    attrs["data_plane.worker.environment_fingerprint"] = key.environment_fingerprint;
    attrs["data_plane.worker.generation"] = std::to_string(key.generation);
}

}  // namespace

std::map<std::string, std::string> plugin_data_plane_envelope_attributes(
    const wire::PayloadEnvelope& envelope,
    std::string_view prefix) {
    const std::string p(prefix);
    std::map<std::string, std::string> attrs;
    attrs[p + ".stable_abi_version"] = envelope.stable_abi_version;
    attrs[p + ".encoding"] = envelope.encoding;
    attrs[p + ".schema_id"] = envelope.schema_id;
    attrs[p + ".schema_version"] = envelope.schema_version;
    attrs[p + ".message_name"] = envelope.message_name;
    attrs[p + ".interface_hash"] = envelope.interface_hash;
    attrs[p + ".payload_digest"] = envelope.payload_digest;
    attrs[p + ".transport"] = envelope.transport;
    return attrs;
}

PluginDataPlaneMaterialization materialize_plugin_data_plane(
    const PluginDataPlaneFacts& facts) {
    PluginDataPlaneMaterialization materialized;
    auto worker_status = validate_process_pool_key(facts.worker);
    if (!worker_status.ok()) {
        add_error(materialized.validation,
                  "OO-DATA-PLANE-001",
                  worker_status.message(),
                  "worker",
                  worker_status.suggestion());
    }

    cache::FingerprintBuilder builder;
    builder.feed_param("data_plane.version", "openocean.plugin_data_plane.v1");
    feed_worker_facts(builder, facts.worker);
    merge_worker_attributes(materialized.snapshot_attributes, facts.worker);

    if (facts.input_envelope.has_value()) {
        auto status = wire::validate_payload_envelope(*facts.input_envelope);
        if (!status.ok()) {
            add_error(materialized.validation,
                      "OO-DATA-PLANE-002",
                      status.message(),
                      "input_envelope",
                      status.suggestion());
        } else {
            merge_prefixed(materialized.snapshot_attributes,
                           plugin_data_plane_envelope_attributes(
                               *facts.input_envelope,
                               "data_plane.input"));
            feed_envelope_facts(builder, "input", *facts.input_envelope);
        }
    }

    if (facts.output_envelope.has_value()) {
        auto status = wire::validate_payload_envelope(*facts.output_envelope);
        if (!status.ok()) {
            add_error(materialized.validation,
                      "OO-DATA-PLANE-003",
                      status.message(),
                      "output_envelope",
                      status.suggestion());
        } else {
            merge_prefixed(materialized.snapshot_attributes,
                           plugin_data_plane_envelope_attributes(
                               *facts.output_envelope,
                               "data_plane.output.envelope"));
            feed_envelope_facts(builder, "output.envelope", *facts.output_envelope);
        }
    }

    for (std::size_t i = 0; i < facts.output_artifacts.size(); ++i) {
        const auto& descriptor = facts.output_artifacts[i];
        const auto prefix = "data_plane.output.artifact." + std::to_string(i);
        auto status = artifact::validate_artifact_descriptor(descriptor);
        if (!status.ok()) {
            add_error(materialized.validation,
                      "OO-DATA-PLANE-004",
                      status.message(),
                      prefix,
                      status.suggestion());
            continue;
        }
        const auto attrs = artifact::is_shared_memory_descriptor(descriptor)
            ? artifact::shared_artifact_snapshot_attributes(descriptor, prefix)
            : artifact::artifact_snapshot_attributes(descriptor, prefix);
        merge_prefixed(materialized.snapshot_attributes, attrs);
        artifact::feed_artifact_cache_facts(builder, prefix, descriptor);
    }

    for (const auto& [key, value] : facts.attributes) {
        if (key.empty()) continue;
        materialized.snapshot_attributes["data_plane.attribute." + key] = value;
        builder.feed_param("attribute." + key, value);
    }

    if (materialized.validation.ok()) {
        const auto fingerprint = builder.finalize_checked();
        if (fingerprint.is_error()) {
            add_error(materialized.validation,
                      "OO-DATA-PLANE-005",
                      fingerprint.status().message(),
                      "cache_identity_fragment",
                      fingerprint.status().suggestion());
        } else {
            materialized.cache_identity_fragment =
                "xxh256:" + fingerprint.value().to_hex();
            materialized.snapshot_attributes["data_plane.cache_identity_fragment"] =
                materialized.cache_identity_fragment;
        }
    }

    return materialized;
}

}  // namespace openocean::process
