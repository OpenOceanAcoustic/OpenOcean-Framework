/// @file fingerprint.cpp
/// @brief FingerprintBuilder 实现 — 字段排序 canonicalization。
///
/// P0 修复：
///   1. 所有参数按键字典序排序后喂入 HashBuilder。
///   2. 每个字段添加类型前缀和分隔符，防止拼接碰撞。
///   3. 整数以大端序写入，双精度浮点规范化后写入。

#include "openocean/cache/fingerprint.hpp"
#include "openocean/hashing/hash_builder.hpp"

#include <nlohmann/json.hpp>

#define XXH_INLINE_ALL
#include "xxhash.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace openocean {
namespace cache {

// ---------------------------------------------------------------------------
// 分隔符 & 域标签（防止注入拼接碰撞）
//
// 分隔符选择 0xFF 01–0x07 确保不与 UTF-8 / 可打印 ASCII 冲突。
// 例如: key="ab", value="c"  → "ab" + 0xFF01 + "c" + 0xFF02
//       key="a",  value="bc" → "a"  + 0xFF01 + "bc"+ 0xFF02
// 二者哈希不同，不会碰撞。
// ---------------------------------------------------------------------------
static constexpr std::uint8_t kSepKeyValue  = 0xFF;
static constexpr std::uint8_t kSepAfterKey  = 0x01;
static constexpr std::uint8_t kSepAfterVal  = 0x02;
static constexpr std::uint8_t kSepPlugin    = 0x03;
static constexpr std::uint8_t kSepSchema    = 0x04;
static constexpr std::uint8_t kSepUpstream  = 0x05;
static constexpr std::uint8_t kTagString    = 0x10;
static constexpr std::uint8_t kTagInt64     = 0x11;
static constexpr std::uint8_t kTagDouble    = 0x12;
static constexpr std::uint8_t kTagDigest    = 0x13;

Status invalid_fingerprint_input(std::string message,
                                 std::string field_path,
                                 std::string suggestion) {
    return Status::Error(ErrorCode::kInvalidArgument,
                         std::move(message),
                         "cache",
                         {},
                         {},
                         std::move(field_path),
                         std::move(suggestion));
}

std::string hex_u64(std::uint64_t value) {
    std::ostringstream out;
    out << std::hex << std::setw(16) << std::setfill('0') << value;
    return out.str();
}

Status append_canonical_json(const nlohmann::json& value,
                             std::string field_path,
                             std::string& out) {
    if (value.is_null()) {
        out += "n;";
        return Status::Ok();
    }
    if (value.is_boolean()) {
        out += value.get<bool>() ? "b:true;" : "b:false;";
        return Status::Ok();
    }
    if (value.is_number_integer()) {
        out += "i:" + std::to_string(value.get<std::int64_t>()) + ';';
        return Status::Ok();
    }
    if (value.is_number_unsigned()) {
        out += "u:" + std::to_string(value.get<std::uint64_t>()) + ';';
        return Status::Ok();
    }
    if (value.is_number_float()) {
        const double number = value.get<double>();
        if (!std::isfinite(number)) {
            return invalid_fingerprint_input("JSON float must be finite",
                                             std::move(field_path),
                                             "Reject NaN and Infinity before creating cache fingerprints.");
        }
        double normalized = number == 0.0 ? 0.0 : number;
        std::uint64_t bits = 0;
        std::memcpy(&bits, &normalized, sizeof(bits));
        out += "f:" + hex_u64(bits) + ';';
        return Status::Ok();
    }
    if (value.is_string()) {
        const auto text = value.get<std::string>();
        out += "s:" + std::to_string(text.size()) + ':';
        out += text;
        out += ';';
        return Status::Ok();
    }
    if (value.is_array()) {
        out += "a:" + std::to_string(value.size()) + '[';
        for (std::size_t i = 0; i < value.size(); ++i) {
            auto status = append_canonical_json(value[i],
                                                field_path + '[' + std::to_string(i) + ']',
                                                out);
            if (!status.ok()) return status;
        }
        out += "];";
        return Status::Ok();
    }
    if (value.is_object()) {
        std::vector<std::string> keys;
        keys.reserve(value.size());
        for (auto it = value.begin(); it != value.end(); ++it) keys.push_back(it.key());
        std::sort(keys.begin(), keys.end());

        out += "o:" + std::to_string(keys.size()) + '{';
        for (const auto& key : keys) {
            out += "k:" + std::to_string(key.size()) + ':';
            out += key;
            out += '=';
            auto status = append_canonical_json(value.at(key), field_path + '.' + key, out);
            if (!status.ok()) return status;
        }
        out += "};";
        return Status::Ok();
    }
    return invalid_fingerprint_input("unsupported JSON value for cache fingerprint",
                                     std::move(field_path),
                                     "Use null, bool, string, number, array, or object values.");
}

// ---------------------------------------------------------------------------
// feed_param 系列 — 仅存储，不计算哈希
// ---------------------------------------------------------------------------

void FingerprintBuilder::feed_param(const std::string& key,
                                    const std::string& value) {
    params_[key] = TypedParam{ParamKind::kString, value};
}

void FingerprintBuilder::feed_param(const std::string& key, double value) {
    params_[key] = TypedParam{ParamKind::kDouble, value};
}

void FingerprintBuilder::feed_param(const std::string& key, std::int64_t value) {
    params_[key] = TypedParam{ParamKind::kInt64, value};
}

void FingerprintBuilder::feed_plugin_version(const std::string& plugin_name,
                                             const std::string& version) {
    plugin_versions_[plugin_name] = version;
}

void FingerprintBuilder::feed_schema_version(const std::string& schema_name,
                                             int version) {
    schema_versions_[schema_name] = version;
}

void FingerprintBuilder::feed_upstream_digest(const hashing::Digest& upstream) {
    upstream_digests_.push_back(upstream);
}

void FingerprintBuilder::feed_environment(const std::string& key,
                                           const std::string& value) {
    environment_[key] = value;
}

void FingerprintBuilder::feed_binary_blob(const void* data, std::size_t size_bytes) {
    // 使用 XXH64 快速摘要大块二进制，嵌入为 Digest
    hashing::Digest blob_hash{};
    auto h = XXH64(data, size_bytes, 0x42494E4152592100ULL);  // seed="BINARY!"
    std::memcpy(blob_hash.bytes.data(), &h, sizeof(h));
    auto h2 = XXH64(data, size_bytes, 0x4152524159212100ULL);  // seed="ARRAY!!"
    std::memcpy(blob_hash.bytes.data() + sizeof(h), &h2, sizeof(h2));
    auto h3 = XXH64(data, size_bytes, 0x4F50454E4F434800ULL);  // seed="OPENOCH"
    std::memcpy(blob_hash.bytes.data() + sizeof(h) * 2, &h3, sizeof(h3));
    auto h4 = XXH64(data, size_bytes, 0x4D31304341434845ULL);  // seed="M10CACHE"
    std::memcpy(blob_hash.bytes.data() + sizeof(h) * 3, &h4, sizeof(h4));
    binary_blobs_.push_back(blob_hash);
}

Status FingerprintBuilder::feed_json(const std::string& domain, const nlohmann::json& value) {
    if (domain.empty()) {
        return invalid_fingerprint_input("JSON fingerprint domain is empty",
                                         "json.domain",
                                         "Use a stable non-empty domain name for JSON payload fingerprints.");
    }
    std::string canonical;
    auto status = append_canonical_json(value, "json." + domain, canonical);
    if (!status.ok()) return status;
    feed_param("json:" + domain, canonical);
    return Status::Ok();
}

Status FingerprintBuilder::validate() const {
    for (const auto& [key, param] : params_) {
        if (key.empty()) {
            return invalid_fingerprint_input("fingerprint parameter key is empty",
                                             "params",
                                             "Use stable non-empty parameter names.");
        }
        if (param.kind == ParamKind::kDouble) {
            const auto value = std::get<double>(param.value);
            if (!std::isfinite(value)) {
                return invalid_fingerprint_input("fingerprint double parameter must be finite",
                                                 "params." + key,
                                                 "Reject NaN and Infinity before creating cache fingerprints.");
            }
        }
    }
    for (const auto& [name, version] : plugin_versions_) {
        if (name.empty() || version.empty()) {
            return invalid_fingerprint_input("plugin version entry must have name and version",
                                             "plugin_versions." + name,
                                             "Declare stable plugin name and version before caching.");
        }
    }
    for (const auto& [name, version] : schema_versions_) {
        if (name.empty() || version <= 0) {
            return invalid_fingerprint_input("schema version entry must have name and positive version",
                                             "schema_versions." + name,
                                             "Declare stable schema name and positive contract version.");
        }
    }
    for (const auto& [key, value] : environment_) {
        if (key.empty() || value.empty()) {
            return invalid_fingerprint_input("environment fingerprint entry must have key and value",
                                             "environment." + key,
                                             "Use stable non-empty environment keys and values.");
        }
    }
    return Status::Ok();
}

// ---------------------------------------------------------------------------
// feed_sorted_params — 按键字典序排序后喂入
// ---------------------------------------------------------------------------

void FingerprintBuilder::feed_sorted_params(hashing::HashBuilder& builder) const {
    // 1. 参数键值对（按 key 排序，std::map 已自动排序）
    for (const auto& [key, param] : params_) {
        // 写入 key + 分隔符
        builder.update(key.data(), key.size());
        builder.update(&kSepKeyValue, 1);
        builder.update(&kSepAfterKey, 1);

        // 写入 value（类型标签 + 值 + 分隔符）
        switch (param.kind) {
        case ParamKind::kString: {
            const auto& s = std::get<std::string>(param.value);
            builder.update(&kTagString, 1);
            builder.update(s.data(), s.size());
            break;
        }
        case ParamKind::kInt64: {
            auto v = std::get<std::int64_t>(param.value);
            builder.update(&kTagInt64, 1);
            builder.update_canonical_u64(static_cast<std::uint64_t>(v));
            break;
        }
        case ParamKind::kDouble: {
            auto v = std::get<double>(param.value);
            builder.update(&kTagDouble, 1);
            builder.update_canonical_f64(v);
            break;
        }
        case ParamKind::kDigest: {
            auto& d = std::get<hashing::Digest>(param.value);
            builder.update(&kTagDigest, 1);
            builder.update(d.bytes.data(), d.bytes.size());
            break;
        }
        }
        builder.update(&kSepKeyValue, 1);
        builder.update(&kSepAfterVal, 1);
    }

    // 2. 插件版本（按名称排序）
    for (const auto& [name, version] : plugin_versions_) {
        builder.update(&kSepPlugin, 1);
        builder.update(name.data(), name.size());
        builder.update(&kSepAfterKey, 1);
        builder.update(version.data(), version.size());
        builder.update(&kSepAfterVal, 1);
    }

    // 3. Schema 版本（按名称排序）
    for (const auto& [name, version] : schema_versions_) {
        builder.update(&kSepSchema, 1);
        builder.update(name.data(), name.size());
        builder.update(&kSepAfterKey, 1);
        builder.update_canonical_u64(static_cast<std::uint64_t>(version));
        builder.update(&kSepAfterVal, 1);
    }

    // 4. 上游摘要（保持顺序）
    for (const auto& d : upstream_digests_) {
        builder.update(&kSepUpstream, 1);
        builder.update(d.bytes.data(), d.bytes.size());
    }

    // 5. 环境摘要（按键排序）
    static constexpr std::uint8_t kSepEnv = 0x06;
    for (const auto& [key, val] : environment_) {
        builder.update(&kSepEnv, 1);
        builder.update(key.data(), key.size());
        builder.update(&kSepAfterKey, 1);
        builder.update(val.data(), val.size());
        builder.update(&kSepAfterVal, 1);
    }

    // 6. 二进制块摘要
    static constexpr std::uint8_t kSepBinary = 0x07;
    for (const auto& d : binary_blobs_) {
        builder.update(&kSepBinary, 1);
        builder.update(d.bytes.data(), d.bytes.size());
    }
}

Fingerprint FingerprintBuilder::finalize() const {
    hashing::HashBuilder builder;
    feed_sorted_params(builder);
    return Fingerprint{builder.finalize()};
}

Result<Fingerprint> FingerprintBuilder::finalize_checked() const {
    auto status = validate();
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    return Result<Fingerprint>::Ok(finalize());
}

namespace {

Status require_text(std::string_view value,
                    std::string field_path,
                    std::string message) {
    if (!value.empty()) return Status::Ok();
    return invalid_fingerprint_input(std::move(message),
                                     std::move(field_path),
                                     "Regenerate the ExecutionPlan from validated Blueprint and plugin contracts.");
}

void feed_pin(FingerprintBuilder& builder,
              std::string prefix,
              const compiler::PlanPinContract& pin) {
    builder.feed_param(prefix + ".pin_id", pin.pin_id);
    builder.feed_param(prefix + ".kind", std::string(blueprint::to_string(pin.kind)));
    builder.feed_param(prefix + ".schema_id", pin.schema_id);
    builder.feed_param(prefix + ".contract_version", static_cast<std::int64_t>(pin.contract_version));
    builder.feed_param(prefix + ".type_id", pin.type_id);
    builder.feed_param(prefix + ".adapter_id", pin.adapter_id);
    builder.feed_param(prefix + ".dataset_mapping_id", pin.dataset_mapping_id);
}

void feed_field_binding(FingerprintBuilder& builder,
                        const std::string& prefix,
                        const contracts::FieldBinding& binding) {
    builder.feed_param(prefix + ".target_field", binding.target_field);
    builder.feed_param(prefix + ".source.type", std::string(contracts::to_string(binding.source.type)));
    builder.feed_param(prefix + ".source.node_id", binding.source.node_id);
    builder.feed_param(prefix + ".source.field_path", binding.source.field_path);
    builder.feed_param(prefix + ".source.value", binding.source.value);
    builder.feed_param(prefix + ".source.parameter_name", binding.source.parameter_name);
    builder.feed_param(prefix + ".mapping.count",
                       static_cast<std::int64_t>(binding.mapping.operations.size()));
    for (std::size_t i = 0; i < binding.mapping.operations.size(); ++i) {
        const auto& op = binding.mapping.operations[i];
        const auto op_prefix = prefix + ".mapping." + std::to_string(i);
        builder.feed_param(op_prefix + ".kind", std::string(contracts::to_string(op.kind)));
        builder.feed_param(op_prefix + ".argument", op.argument);
    }
}

void feed_connection(FingerprintBuilder& builder,
                     const std::string& prefix,
                     const compiler::PlanConnectionContract& connection) {
    builder.feed_param(prefix + ".resolution", std::string(compiler::to_string(connection.resolution)));
    builder.feed_param(prefix + ".upstream_schema_id", connection.upstream_schema_id);
    builder.feed_param(prefix + ".downstream_schema_id", connection.downstream_schema_id);
    builder.feed_param(prefix + ".adapter_id", connection.adapter_id);
    builder.feed_param(prefix + ".adapter_version", connection.adapter_version);
    builder.feed_param(prefix + ".adapter_lossy", connection.adapter_lossy ? "true" : "false");
    builder.feed_param(prefix + ".adapter_requires_confirmation",
                       connection.adapter_requires_confirmation ? "true" : "false");
    builder.feed_param(prefix + ".field_binding_count",
                       static_cast<std::int64_t>(connection.field_bindings.size()));
    for (std::size_t i = 0; i < connection.field_bindings.size(); ++i) {
        feed_field_binding(builder,
                           prefix + ".field_bindings." + std::to_string(i),
                           connection.field_bindings[i]);
    }
}

Status validate_pin(const compiler::PlanPinContract& pin, const std::string& prefix) {
    auto status = require_text(pin.pin_id, prefix + ".pin_id", "plan pin id is empty");
    if (!status.ok()) return status;
    if (pin.kind != blueprint::PinKind::kData) return Status::Ok();
    status = require_text(pin.schema_id, prefix + ".schema_id", "plan pin schema id is empty");
    if (!status.ok()) return status;
    status = require_text(pin.type_id, prefix + ".type_id", "plan pin type id is empty");
    if (!status.ok()) return status;
    if (pin.contract_version == 0) {
        return invalid_fingerprint_input("plan pin contract version must be positive",
                                         prefix + ".contract_version",
                                         "Use a positive schema contract version.");
    }
    return Status::Ok();
}

}  // namespace

Result<Fingerprint> fingerprint_execution_plan(const compiler::ExecutionPlan& plan) {
    auto status = require_text(plan.id, "plan.id", "execution plan id is empty");
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    status = require_text(plan.graph_id, "plan.graph_id", "execution plan graph id is empty");
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    if (plan.nodes.empty()) {
        return Result<Fingerprint>::Error(invalid_fingerprint_input(
            "execution plan must contain nodes",
            "plan.nodes",
            "Compile a non-empty Blueprint Graph before creating cache fingerprints."));
    }
    if (plan.topological_order.empty()) {
        return Result<Fingerprint>::Error(invalid_fingerprint_input(
            "execution plan topological order is empty",
            "plan.topological_order",
            "Regenerate the ExecutionPlan from GraphCompiler."));
    }

    FingerprintBuilder builder;
    builder.feed_param("plan.id", plan.id);
    builder.feed_param("plan.graph_id", plan.graph_id);
    builder.feed_param("plan.version", static_cast<std::int64_t>(plan.version));
    builder.feed_param("plan.blueprint_digest", plan.blueprint_digest);
    builder.feed_param("plan.execution_model",
                       std::string(blueprint::to_string(plan.execution_model)));
    builder.feed_param("plan.context_schema_version",
                       static_cast<std::int64_t>(plan.context_schema_version));
    status = builder.feed_json("plan.control_policy", nlohmann::json(plan.control_policy));
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    status = builder.feed_json("plan.simulation", nlohmann::json(plan.simulation));
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    status = builder.feed_json("plan.language", nlohmann::json(plan.language));
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
    status = builder.feed_json("plan.control_flow", nlohmann::json(plan.control_flow));
    if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));

    auto nodes = plan.nodes;
    std::sort(nodes.begin(), nodes.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.node_id < rhs.node_id;
    });
    for (auto& node : nodes) {
        const auto node_prefix = "nodes." + node.node_id;
        status = require_text(node.node_id, node_prefix + ".node_id", "plan node id is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(node.manifest_node_id,
                              node_prefix + ".manifest_node_id",
                              "plan node manifest id is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(node.plugin_id, node_prefix + ".plugin_id", "plan node plugin id is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        if (node.contract_version == 0) {
            return Result<Fingerprint>::Error(invalid_fingerprint_input(
                "plan node contract version must be positive",
                node_prefix + ".contract_version",
                "Use a positive node contract version."));
        }

        builder.feed_param(node_prefix + ".manifest_node_id", node.manifest_node_id);
        builder.feed_param(node_prefix + ".plugin_id", node.plugin_id);
        builder.feed_param(node_prefix + ".plugin_version", node.plugin_version);
        builder.feed_param(node_prefix + ".abi_version", node.abi_version);
        builder.feed_param(node_prefix + ".contract_version",
                           static_cast<std::int64_t>(node.contract_version));
        builder.feed_param(node_prefix + ".adapter_id", node.adapter_id);
        builder.feed_param(node_prefix + ".adapter_version", node.adapter_version);
        builder.feed_param(node_prefix + ".dataset_mapping_id", node.dataset_mapping_id);
        builder.feed_param(node_prefix + ".input_mode", node.input_mode);
        builder.feed_param(node_prefix + ".streaming_mode", node.streaming_mode);
        builder.feed_param(node_prefix + ".configuration_digest", node.configuration_digest);
        builder.feed_param(node_prefix + ".activation_mode",
                           std::string(blueprint::to_string(node.activation_mode)));
        status = builder.feed_json(node_prefix + ".control", nlohmann::json(node.control));
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = builder.feed_json(node_prefix + ".execution", nlohmann::json(node.execution));
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));

        std::sort(node.inputs.begin(), node.inputs.end(), [](const auto& lhs, const auto& rhs) {
            return lhs.pin_id < rhs.pin_id;
        });
        for (const auto& pin : node.inputs) {
            const auto pin_prefix = node_prefix + ".inputs." + pin.pin_id;
            status = validate_pin(pin, pin_prefix);
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
            feed_pin(builder, pin_prefix, pin);
        }
        std::sort(node.outputs.begin(), node.outputs.end(), [](const auto& lhs, const auto& rhs) {
            return lhs.pin_id < rhs.pin_id;
        });
        for (const auto& pin : node.outputs) {
            const auto pin_prefix = node_prefix + ".outputs." + pin.pin_id;
            status = validate_pin(pin, pin_prefix);
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
            feed_pin(builder, pin_prefix, pin);
        }
    }

    auto edges = plan.edges;
    std::sort(edges.begin(), edges.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.edge_id < rhs.edge_id;
    });
    for (const auto& edge : edges) {
        const auto edge_prefix = "edges." + edge.edge_id;
        status = require_text(edge.edge_id, edge_prefix + ".edge_id", "plan edge id is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(edge.from_node_id, edge_prefix + ".from_node_id", "plan edge source node is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(edge.from_pin_id, edge_prefix + ".from_pin_id", "plan edge source pin is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(edge.to_node_id, edge_prefix + ".to_node_id", "plan edge target node is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        status = require_text(edge.to_pin_id, edge_prefix + ".to_pin_id", "plan edge target pin is empty");
        if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        if (edge.kind == blueprint::EdgeKind::kData) {
            status = require_text(edge.schema_id, edge_prefix + ".schema_id", "plan edge schema id is empty");
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
            status = require_text(edge.from_type_id, edge_prefix + ".from_type_id", "plan edge source type is empty");
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
            status = require_text(edge.to_type_id, edge_prefix + ".to_type_id", "plan edge target type is empty");
            if (!status.ok()) return Result<Fingerprint>::Error(std::move(status));
        }

        builder.feed_param(edge_prefix + ".from_node_id", edge.from_node_id);
        builder.feed_param(edge_prefix + ".from_pin_id", edge.from_pin_id);
        builder.feed_param(edge_prefix + ".to_node_id", edge.to_node_id);
        builder.feed_param(edge_prefix + ".to_pin_id", edge.to_pin_id);
        builder.feed_param(edge_prefix + ".kind", std::string(blueprint::to_string(edge.kind)));
        builder.feed_param(edge_prefix + ".schema_id", edge.schema_id);
        builder.feed_param(edge_prefix + ".contract_version",
                           static_cast<std::int64_t>(edge.contract_version));
        builder.feed_param(edge_prefix + ".from_type_id", edge.from_type_id);
        builder.feed_param(edge_prefix + ".to_type_id", edge.to_type_id);
        if (edge.connection.resolution != compiler::PlanConnectionResolution::kUnknown) {
            feed_connection(builder, edge_prefix + ".connection", edge.connection);
        }
    }

    for (std::size_t i = 0; i < plan.topological_order.size(); ++i) {
        if (plan.topological_order[i].empty()) {
            return Result<Fingerprint>::Error(invalid_fingerprint_input(
                "execution plan topological order contains an empty node id",
                "plan.topological_order." + std::to_string(i),
                "Regenerate the ExecutionPlan from GraphCompiler."));
        }
        builder.feed_param("topological_order." + std::to_string(i), plan.topological_order[i]);
    }

    return builder.finalize_checked();
}

}  // namespace cache
}  // namespace openocean
