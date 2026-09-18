#include "openocean/identity/execution_identity.hpp"
/// @file test_fingerprint.cpp
/// @brief Fingerprint + FingerprintBuilder + CacheKey 完整测试。

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <nlohmann/json.hpp>

#include "openocean/cache/cache_key.hpp"
#include "openocean/cache/fingerprint.hpp"
#include "openocean/compiler/execution_plan.hpp"

using namespace openocean::cache;
using namespace openocean::compiler;
using namespace openocean::hashing;

namespace {

ExecutionPlan cache_plan() {
    ExecutionPlan plan;
    plan.id = "plan-cache-v0";
    plan.graph_id = "graph-cache";
    plan.version = 0;

    PlanNode source;
    source.node_id = "source";
    source.manifest_node_id = "Builtin.Constant";
    source.plugin_id = "openocean.builtin";
    source.contract_version = 1;
    PlanPinContract source_output;
    source_output.pin_id = "value";
    source_output.schema_id = "BuiltinParameters";
    source_output.type_id = "builtin.parameters";
    source.outputs.push_back(std::move(source_output));

    PlanNode sink;
    sink.node_id = "sink";
    sink.manifest_node_id = "Builtin.DataSave";
    sink.plugin_id = "openocean.builtin";
    sink.contract_version = 1;
    sink.adapter_id = "file_adapter";
    sink.dataset_mapping_id = "mapping_v1";
    sink.input_mode = "memory";
    PlanPinContract sink_input;
    sink_input.pin_id = "data";
    sink_input.schema_id = "BuiltinParameters";
    sink_input.type_id = "builtin.parameters";
    sink.inputs.push_back(std::move(sink_input));

    PlanEdge edge;
    edge.edge_id = "e_source_sink";
    edge.from_node_id = "source";
    edge.from_pin_id = "value";
    edge.to_node_id = "sink";
    edge.to_pin_id = "data";
    edge.schema_id = "BuiltinParameters";
    edge.contract_version = 1;
    edge.from_type_id = "builtin.parameters";
    edge.to_type_id = "builtin.parameters";

    plan.nodes = {source, sink};
    plan.edges = {edge};
    plan.topological_order = {"source", "sink"};
    return plan;
}

}  // namespace

TEST_CASE("FingerprintBuilder: 空构建产生有效指纹", "[cache]") {
    FingerprintBuilder fb;
    auto fp = fb.finalize();
    REQUIRE_FALSE(fp.to_hex().empty());
    REQUIRE(fp.to_hex().size() == 64);  // 256 bits = 64 hex
}

TEST_CASE("FingerprintBuilder: 相同输入相同指纹", "[cache]") {
    auto build = []() {
        FingerprintBuilder fb;
        fb.feed_param("frequency", 1000.0);
        fb.feed_param("depth", 50.0);
        fb.feed_plugin_version("compute", "1.2.3");
        return fb.finalize();
    };
    REQUIRE(build() == build());
}

TEST_CASE("FingerprintBuilder: 参数字段顺序不影响指纹", "[cache]") {
    FingerprintBuilder first;
    first.feed_param("frequency", 1000.0);
    first.feed_param("depth", 50.0);
    first.feed_plugin_version("builtin", "0.7.0");

    FingerprintBuilder second;
    second.feed_plugin_version("builtin", "0.7.0");
    second.feed_param("depth", 50.0);
    second.feed_param("frequency", 1000.0);

    REQUIRE(first.finalize_checked().ok());
    REQUIRE(second.finalize_checked().ok());
    REQUIRE(first.finalize_checked().value() == second.finalize_checked().value());
}

TEST_CASE("FingerprintBuilder: 不同参数不同指纹", "[cache]") {
    auto fp1 = []() {
        FingerprintBuilder fb;
        fb.feed_param("freq", 1000.0);
        return fb.finalize();
    }();
    auto fp2 = []() {
        FingerprintBuilder fb;
        fb.feed_param("freq", 2000.0);  // 不同值
        return fb.finalize();
    }();
    REQUIRE_FALSE(fp1 == fp2);
}

TEST_CASE("FingerprintBuilder: 插件版本变化导致指纹变化", "[cache]") {
    auto fp1 = []() {
        FingerprintBuilder fb;
        fb.feed_plugin_version("compute", "1.0.0");
        return fb.finalize();
    }();
    auto fp2 = []() {
        FingerprintBuilder fb;
        fb.feed_plugin_version("compute", "2.0.0");
        return fb.finalize();
    }();
    REQUIRE_FALSE(fp1 == fp2);
}

TEST_CASE("FingerprintBuilder: Schema 版本变化导致指纹变化", "[cache]") {
    auto fp1 = []() {
        FingerprintBuilder fb;
        fb.feed_schema_version("SSP", 1);
        return fb.finalize();
    }();
    auto fp2 = []() {
        FingerprintBuilder fb;
        fb.feed_schema_version("SSP", 2);
        return fb.finalize();
    }();
    REQUIRE_FALSE(fp1 == fp2);
}

TEST_CASE("FingerprintBuilder: upstream digest 影响指纹", "[cache]") {
    Digest upstream1, upstream2;
    upstream1.bytes[0] = 0xAA;
    upstream2.bytes[0] = 0xBB;

    FingerprintBuilder fb1;
    fb1.feed_upstream_digest(upstream1);
    auto fp1 = fb1.finalize();

    FingerprintBuilder fb2;
    fb2.feed_upstream_digest(upstream2);
    auto fp2 = fb2.finalize();

    REQUIRE_FALSE(fp1 == fp2);
}

TEST_CASE("FingerprintBuilder: 字符串和整数参数", "[cache]") {
    FingerprintBuilder fb1;
    fb1.feed_param("mode", "coherent");
    fb1.feed_param("nrays", static_cast<std::int64_t>(1000));
    auto fp1 = fb1.finalize();

    FingerprintBuilder fb2;
    fb2.feed_param("mode", "coherent");
    fb2.feed_param("nrays", static_cast<std::int64_t>(1000));
    auto fp2 = fb2.finalize();

    REQUIRE(fp1 == fp2);
}

TEST_CASE("FingerprintBuilder: checked finalize rejects unsafe semantic inputs", "[cache]") {
    {
        FingerprintBuilder fb;
        fb.feed_param("", "missing-key");
        auto result = fb.finalize_checked();
        REQUIRE(result.is_error());
        REQUIRE(result.status().code() == openocean::ErrorCode::kInvalidArgument);
    }
    {
        FingerprintBuilder fb;
        fb.feed_param("nan", std::numeric_limits<double>::quiet_NaN());
        auto result = fb.finalize_checked();
        REQUIRE(result.is_error());
        REQUIRE(result.status().code() == openocean::ErrorCode::kInvalidArgument);
    }
    {
        FingerprintBuilder fb;
        fb.feed_schema_version("BuiltinParameters", -1);
        auto result = fb.finalize_checked();
        REQUIRE(result.is_error());
        REQUIRE(result.status().field_path() == "schema_versions.BuiltinParameters");
    }
}

TEST_CASE("FingerprintBuilder: JSON canonicalization is object-order independent", "[cache]") {
    nlohmann::json left = {
        {"range_m", 1500.0},
        {"source", {{"id", "ship-1"}, {"sl_db", 180}}},
        {"bands", nlohmann::json::array({100, 200, 400})},
    };
    nlohmann::json right = {
        {"bands", nlohmann::json::array({100, 200, 400})},
        {"source", {{"sl_db", 180}, {"id", "ship-1"}}},
        {"range_m", 1500.0},
    };

    FingerprintBuilder a;
    REQUIRE(a.feed_json("payload", left).ok());
    FingerprintBuilder b;
    REQUIRE(b.feed_json("payload", right).ok());

    REQUIRE(a.finalize_checked().ok());
    REQUIRE(b.finalize_checked().ok());
    REQUIRE(a.finalize_checked().value() == b.finalize_checked().value());

    right["bands"] = nlohmann::json::array({100, 400, 200});
    FingerprintBuilder c;
    REQUIRE(c.feed_json("payload", right).ok());
    REQUIRE(a.finalize_checked().value() != c.finalize_checked().value());
}

TEST_CASE("FingerprintBuilder: JSON rejects empty domains and non-finite floats", "[cache]") {
    FingerprintBuilder empty_domain;
    REQUIRE(empty_domain.feed_json("", nlohmann::json::object()).is_error());

    FingerprintBuilder non_finite;
    nlohmann::json payload;
    payload["bad"] = std::numeric_limits<double>::infinity();
    REQUIRE(non_finite.feed_json("payload", payload).is_error());
}

TEST_CASE("FingerprintBuilder: ExecutionPlan fingerprint covers semantic plan fields", "[cache]") {
    auto plan = cache_plan();
    auto shuffled = plan;
    std::reverse(shuffled.nodes.begin(), shuffled.nodes.end());

    auto fp = fingerprint_execution_plan(plan);
    auto shuffled_fp = fingerprint_execution_plan(shuffled);
    REQUIRE(fp.ok());
    REQUIRE(shuffled_fp.ok());
    REQUIRE(fp.value() == shuffled_fp.value());

    auto changed_type = plan;
    changed_type.nodes[1].inputs[0].type_id = "builtin.value";
    auto changed_type_fp = fingerprint_execution_plan(changed_type);
    REQUIRE(changed_type_fp.ok());
    REQUIRE(fp.value() != changed_type_fp.value());

    auto changed_adapter = plan;
    changed_adapter.nodes[1].adapter_id = "different_adapter";
    auto changed_adapter_fp = fingerprint_execution_plan(changed_adapter);
    REQUIRE(changed_adapter_fp.ok());
    REQUIRE(fp.value() != changed_adapter_fp.value());

    auto changed_connection_adapter = plan;
    changed_connection_adapter.edges[0].connection.resolution = PlanConnectionResolution::kAdapter;
    changed_connection_adapter.edges[0].connection.upstream_schema_id = "BuiltinParameters";
    changed_connection_adapter.edges[0].connection.downstream_schema_id = "BuiltinParameters";
    changed_connection_adapter.edges[0].connection.adapter_id = "edge_adapter_a";
    changed_connection_adapter.edges[0].connection.adapter_version = "1.0.0";
    auto changed_connection_adapter_fp = fingerprint_execution_plan(changed_connection_adapter);
    REQUIRE(changed_connection_adapter_fp.ok());
    REQUIRE(fp.value() != changed_connection_adapter_fp.value());

    auto changed_connection_version = changed_connection_adapter;
    changed_connection_version.edges[0].connection.adapter_version = "2.0.0";
    auto changed_connection_version_fp = fingerprint_execution_plan(changed_connection_version);
    REQUIRE(changed_connection_version_fp.ok());
    REQUIRE(changed_connection_adapter_fp.value() != changed_connection_version_fp.value());

    auto changed_mapping = plan;
    changed_mapping.edges[0].connection.resolution = PlanConnectionResolution::kDeclarativeMapping;
    changed_mapping.edges[0].connection.upstream_schema_id = "BuiltinParameters";
    changed_mapping.edges[0].connection.downstream_schema_id = "BuiltinParameters";
    openocean::contracts::FieldBinding binding;
    binding.target_field = "data";
    binding.source = openocean::contracts::BindingSource::upstream_field("source", "value");
    binding.mapping.operations.push_back(openocean::contracts::MappingOperation{
        .kind = openocean::contracts::MappingOperationKind::kScale,
        .argument = "1.0",
    });
    changed_mapping.edges[0].connection.field_bindings.push_back(binding);
    auto changed_mapping_fp = fingerprint_execution_plan(changed_mapping);
    REQUIRE(changed_mapping_fp.ok());
    REQUIRE(fp.value() != changed_mapping_fp.value());

    auto changed_mapping_argument = changed_mapping;
    changed_mapping_argument.edges[0].connection.field_bindings[0].mapping.operations[0].argument =
        "2.0";
    auto changed_mapping_argument_fp = fingerprint_execution_plan(changed_mapping_argument);
    REQUIRE(changed_mapping_argument_fp.ok());
    REQUIRE(changed_mapping_fp.value() != changed_mapping_argument_fp.value());

    auto hybrid = plan;
    hybrid.version = 4;
    hybrid.execution_model = openocean::blueprint::GraphExecutionModel::kHybridToken;
    hybrid.context_schema_version = 1;
    hybrid.control_flow.entry_node_id = "source";
    hybrid.control_flow.successors.push_back({"exec-source-sink", "source", "out", "sink", "in"});
    auto hybrid_fp = fingerprint_execution_plan(hybrid);
    REQUIRE(hybrid_fp.ok());

    auto changed_successor = hybrid;
    changed_successor.control_flow.successors[0].source_pin_id = "other";
    auto changed_successor_fp = fingerprint_execution_plan(changed_successor);
    REQUIRE(changed_successor_fp.ok());
    REQUIRE(hybrid_fp.value() != changed_successor_fp.value());

    auto changed_activation = hybrid;
    changed_activation.nodes[0].activation_mode =
        openocean::blueprint::NodeActivationMode::kPureData;
    auto changed_activation_fp = fingerprint_execution_plan(changed_activation);
    REQUIRE(changed_activation_fp.ok());
    REQUIRE(hybrid_fp.value() != changed_activation_fp.value());
}

TEST_CASE("FingerprintBuilder: ExecutionPlan fingerprint rejects incomplete contracts", "[cache]") {
    auto plan = cache_plan();
    plan.nodes[0].outputs[0].schema_id.clear();

    auto result = fingerprint_execution_plan(plan);
    REQUIRE(result.is_error());
    REQUIRE(result.status().code() == openocean::ErrorCode::kInvalidArgument);
    REQUIRE(result.status().field_path() == "nodes.source.outputs.value.schema_id");
}

TEST_CASE("CacheKey: to_string 格式", "[cache]") {
    FingerprintBuilder fb;
    fb.feed_plugin_version("compute", "1.2.3");
    auto fp = fb.finalize();

    CacheKey key{fp.digest, "compute", "1.2.3"};
    std::string s = key.to_string();
    REQUIRE(s.find("compute") != std::string::npos);
    REQUIRE(s.find("1.2.3") != std::string::npos);
}

TEST_CASE("Plan identity versions both endpoint schemas and callable semantics",
          "[cache][identity]") {
    auto plan = cache_plan();
    auto& connection = plan.edges[0].connection;
    connection.resolution = PlanConnectionResolution::kDirectBinding;
    connection.upstream_schema_id = connection.downstream_schema_id = "BuiltinParameters";
    connection.upstream_schema_version = connection.downstream_schema_version = "1.0.0";
    const auto original = fingerprint_execution_plan(plan);
    REQUIRE(original.ok());
    for (const bool upstream : {true, false}) {
        auto changed = plan;
        auto& endpoint = upstream ? changed.edges[0].connection.upstream_schema_version
                                  : changed.edges[0].connection.downstream_schema_version;
        endpoint = "2.0.0";
        const auto updated = fingerprint_execution_plan(changed);
        REQUIRE(updated.ok());
        CHECK(updated.value() != original.value());
    }
    auto reordered = plan;
    std::reverse(reordered.nodes.begin(), reordered.nodes.end());
    REQUIRE(fingerprint_execution_plan(reordered).ok());
    CHECK(fingerprint_execution_plan(reordered).value() == original.value());
    auto changed = plan;
    changed.nodes[0].language.kind = openocean::blueprint::LanguageNodeKind::kCall;
    changed.nodes[0].language.target_asset_id = "another-callable";
    REQUIRE(fingerprint_execution_plan(changed).ok());
    CHECK(fingerprint_execution_plan(changed).value() != original.value());
}

TEST_CASE("Identity strings cannot impersonate adjacent fields", "[cache][identity][defensive]") {
    FingerprintBuilder one, two;
    one.feed_environment("ab", "c");
    two.feed_environment("a", "bc");
    CHECK(one.finalize() != two.finalize());
    FingerprintBuilder reversed, ordered;
    ordered.feed_environment("b", "2");
    ordered.feed_environment("a", "1");
    reversed.feed_environment("a", "1");
    reversed.feed_environment("b", "2");
    CHECK(ordered.finalize() == reversed.finalize());
}

TEST_CASE("Plan v3 identity distinguishes typed literal field paths and ignores author metadata",
          "[cache][structured]") {
    auto plan = cache_plan();
    auto first = fingerprint_execution_plan(plan);
    REQUIRE(first.ok());
    auto edited = plan;
    edited.blueprint_revision += 1;
    edited.blueprint_authoring_digest = "editor-only";
    REQUIRE(fingerprint_execution_plan(edited).ok());
    CHECK(fingerprint_execution_plan(edited).value() == first.value());
    CHECK(kFingerprintIdentityVersion == "openocean.semantic_identity.v3");
    CHECK_THROWS(ExecutionPlan::from_json("{invalid"));
}

TEST_CASE("Semantic JSON fingerprints preserve unsigned integer boundaries", "[cache][identity]") {
    const auto fingerprint = [](const nlohmann::json& value) {
        FingerprintBuilder builder;
        REQUIRE(builder.feed_json("boundary", value).ok());
        return builder.finalize();
    };
    REQUIRE(fingerprint(std::uint64_t{0}) == fingerprint(std::int64_t{0}));
    REQUIRE(fingerprint(std::numeric_limits<std::uint64_t>::max()) !=
            fingerprint(std::int64_t{-1}));
    REQUIRE(fingerprint(std::uint64_t{1} << 63U) !=
            fingerprint(std::numeric_limits<std::int64_t>::min()));
    REQUIRE(fingerprint(std::numeric_limits<std::int64_t>::max()) !=
            fingerprint(std::uint64_t{1} << 63U));
    REQUIRE(fingerprint(1) != fingerprint(1.0));
    REQUIRE(fingerprint(nlohmann::json{{"a", 1}, {"b", 2}}) ==
            fingerprint(nlohmann::json{{"b", 2}, {"a", 1}}));
}

TEST_CASE("Semantic JSON depth failure leaves fingerprint parameters untouched",
          "[cache][identity]") {
    nlohmann::json nested = 0;
    for (int i = 0; i != 66; ++i) nested = nlohmann::json::array({std::move(nested)});
    FingerprintBuilder builder;
    REQUIRE(builder.feed_json("valid", 1).ok());
    const auto before = builder.finalize();
    REQUIRE_FALSE(builder.feed_json("invalid", nested).ok());
    REQUIRE(builder.finalize() == before);
}

TEST_CASE("Language program identities normalize definition storage order", "[cache][identity]") {
    LanguageProgram first;
    first.root_asset_id = "root";
    CompiledCallable a;
    a.asset_id = "a";
    CompiledCallable b;
    b.asset_id = "b";
    first.callables = {a, b};
    auto second = first;
    std::reverse(second.callables.begin(), second.callables.end());
    REQUIRE(openocean::identity::fingerprint_language_program(first).value() ==
            openocean::identity::fingerprint_language_program(second).value());
    second.callables.front().asset_id = "b::nested";
    REQUIRE(openocean::identity::fingerprint_language_program(first).value() !=
            openocean::identity::fingerprint_language_program(second).value());
}
