#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "openocean/contracts/adapter_contract.hpp"
#include "openocean/contracts/artifact_ref.hpp"
#include "openocean/contracts/field_binding.hpp"
#include "openocean/contracts/payload_schema.hpp"

using namespace openocean;
using namespace openocean::contracts;

namespace {

bool has_code(const ContractValidationResult& result, std::string_view code) {
    return std::any_of(result.diagnostics.begin(), result.diagnostics.end(),
                       [&](const auto& diagnostic) { return diagnostic.code == code; });
}

PayloadSchema detector_input_schema() {
    PayloadSchema schema;
    schema.schema_id = "vendor.detector.input.v1";
    schema.schema_version = "1.0.0";

    FieldSchema tensor;
    tensor.id = "tensor_samples";
    tensor.type = PayloadValueType::kTensorFloat64;
    tensor.required = true;
    tensor.unit = "1";
    tensor.shape = {-1, -1};
    tensor.semantic_tags = {"array", "time_series"};
    tensor.description = "Receiver sampled tensor.";
    schema.fields.push_back(std::move(tensor));

    FieldSchema sample_rate;
    sample_rate.id = "sample_rate_hz";
    sample_rate.type = PayloadValueType::kFloat64;
    sample_rate.required = true;
    sample_rate.unit = "Hz";
    sample_rate.min = 1.0;
    schema.fields.push_back(std::move(sample_rate));

    FieldSchema threshold;
    threshold.id = "threshold_db";
    threshold.type = PayloadValueType::kFloat64;
    threshold.required = true;
    threshold.default_value = "12.0";
    threshold.unit = "dB";
    schema.fields.push_back(std::move(threshold));
    return schema;
}

ArtifactRef tensor_artifact() {
    ArtifactRef artifact;
    artifact.artifact_id = "artifact-pe-tensor-001";
    artifact.schema_id = "vendor.compute.tensor_field.v1";
    artifact.schema_version = "1.0.0";
    artifact.media_type = "application/vnd.openocean.artifact";
    artifact.artifact_uri = "artifact://run/pe-tensor.bin";
    artifact.digest = "sha256:001122";
    artifact.size_bytes = 4096;
    artifact.producer_node_id = "compute_node";
    artifact.producer_plugin_id = "vendor.compute";
    artifact.producer_plugin_version = "2.1.0";
    return artifact;
}

}  // namespace

TEST_CASE("PayloadSchema round-trips and validates declared plugin payload fields",
          "[contracts][unit][m13]") {
    const auto schema = detector_input_schema();

    const auto validation = schema.validate();
    REQUIRE(validation.ok());

    auto parsed = PayloadSchema::from_json(schema.to_json());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value() == schema);
    REQUIRE(parsed.value().field("tensor_samples") != nullptr);
    REQUIRE(parsed.value().field("missing") == nullptr);
}

TEST_CASE("PayloadSchema reports missing ids and duplicate fields defensively",
          "[contracts][unit][m13][defensive]") {
    auto schema = detector_input_schema();
    schema.schema_id.clear();
    schema.fields.push_back(schema.fields.front());
    schema.fields[1].type = PayloadValueType::kUnknown;
    schema.fields[1].min = 100.0;
    schema.fields[1].max = 1.0;

    const auto validation = schema.validate();

    REQUIRE_FALSE(validation.ok());
    REQUIRE(has_code(validation, "OO-CONTRACT-SCHEMA-001"));
    REQUIRE(has_code(validation, "OO-CONTRACT-SCHEMA-004"));
    REQUIRE(has_code(validation, "OO-CONTRACT-SCHEMA-005"));
    REQUIRE(has_code(validation, "OO-CONTRACT-SCHEMA-006"));
    REQUIRE_FALSE(PayloadSchema::from_json("{").ok());
}

TEST_CASE("ArtifactRef validates framework-level payload audit envelope",
          "[contracts][unit][m13][audit]") {
    auto artifact = tensor_artifact();

    REQUIRE(artifact.validate().ok());

    auto parsed = ArtifactRef::from_json(artifact.to_json());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value() == artifact);

    artifact.digest.clear();
    artifact.producer_plugin_id.clear();
    artifact.size_bytes = 0;
    const auto validation = artifact.validate();
    REQUIRE_FALSE(validation.ok());
    REQUIRE(has_code(validation, "OO-CONTRACT-ARTIFACT-004"));
    REQUIRE(has_code(validation, "OO-CONTRACT-ARTIFACT-007"));
    REQUIRE(has_code(validation, "OO-CONTRACT-ARTIFACT-011"));
    REQUIRE_FALSE(ArtifactRef::from_json("{").ok());
}

TEST_CASE("FieldBinding expresses upstream fields, fixed values, graph params, and mapping ops",
          "[contracts][unit][m13]") {
    FieldBinding binding;
    binding.target_field = "threshold_db";
    binding.source = BindingSource::fixed_value("12.0");

    FieldBinding samples;
    samples.target_field = "tensor_samples";
    samples.source = BindingSource::upstream_field("producer_node", "tensor_grid");
    samples.mapping.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kSelect,
        .argument = "receiver_index=3",
    });
    samples.mapping.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kScale,
        .argument = "1.0",
    });

    REQUIRE(binding.validate(detector_input_schema()).ok());
    REQUIRE(samples.validate(detector_input_schema()).ok());

    auto parsed = FieldBinding::from_json(samples.to_json());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value() == samples);

    binding.target_field = "not_in_schema";
    const auto validation = binding.validate(detector_input_schema());
    REQUIRE_FALSE(validation.ok());
    REQUIRE(has_code(validation, "OO-CONTRACT-BINDING-002"));

    FieldBinding graph_param;
    graph_param.target_field = "sample_rate_hz";
    graph_param.source = BindingSource::graph_param("sample_rate_hz");
    REQUIRE(graph_param.validate(detector_input_schema()).ok());

    FieldBinding runtime_param;
    runtime_param.target_field = "threshold_db";
    runtime_param.source = BindingSource::runtime_param("threshold_override_db");
    REQUIRE(runtime_param.validate(detector_input_schema()).ok());

    FieldBinding adapter_output;
    adapter_output.target_field = "tensor_samples";
    adapter_output.source = BindingSource::adapter_output("sampled.tensor");
    REQUIRE(adapter_output.validate(detector_input_schema()).ok());

    FieldBinding invalid_source;
    invalid_source.target_field = "tensor_samples";
    invalid_source.source.type = BindingSourceType::kUnknown;
    auto invalid_source_result = invalid_source.validate(detector_input_schema());
    REQUIRE_FALSE(invalid_source_result.ok());
    REQUIRE(has_code(invalid_source_result, "OO-CONTRACT-BINDING-003"));

    FieldBinding invalid_upstream;
    invalid_upstream.target_field = "tensor_samples";
    invalid_upstream.source = BindingSource::upstream_field("", "");
    auto invalid_upstream_result = invalid_upstream.validate(detector_input_schema());
    REQUIRE_FALSE(invalid_upstream_result.ok());
    REQUIRE(has_code(invalid_upstream_result, "OO-CONTRACT-BINDING-004"));

    FieldBinding invalid_param;
    invalid_param.target_field = "threshold_db";
    invalid_param.source = BindingSource::graph_param("");
    auto invalid_param_result = invalid_param.validate(detector_input_schema());
    REQUIRE_FALSE(invalid_param_result.ok());
    REQUIRE(has_code(invalid_param_result, "OO-CONTRACT-BINDING-005"));

    FieldBinding invalid_adapter_output;
    invalid_adapter_output.target_field = "tensor_samples";
    invalid_adapter_output.source = BindingSource::adapter_output("");
    auto invalid_adapter_result = invalid_adapter_output.validate(detector_input_schema());
    REQUIRE_FALSE(invalid_adapter_result.ok());
    REQUIRE(has_code(invalid_adapter_result, "OO-CONTRACT-BINDING-006"));

    FieldBinding invalid_mapping;
    invalid_mapping.target_field = "tensor_samples";
    invalid_mapping.source = BindingSource::adapter_output("sampled.tensor");
    invalid_mapping.mapping.operations.push_back(MappingOperation{});
    auto invalid_mapping_result = invalid_mapping.validate(detector_input_schema());
    REQUIRE_FALSE(invalid_mapping_result.ok());
    REQUIRE(has_code(invalid_mapping_result, "OO-CONTRACT-MAPPING-001"));
    REQUIRE_FALSE(FieldBinding::from_json("{").ok());
}

TEST_CASE("MappingExpression validates the M16.1 declarative operation contract",
          "[contracts][unit][m16][defensive]") {
    REQUIRE(is_supported_declarative_mapping_operation(MappingOperationKind::kRename));
    REQUIRE(is_supported_declarative_mapping_operation(MappingOperationKind::kSelect));
    REQUIRE(is_supported_declarative_mapping_operation(MappingOperationKind::kDefaultValue));
    REQUIRE(is_supported_declarative_mapping_operation(MappingOperationKind::kScale));
    REQUIRE(is_supported_declarative_mapping_operation(MappingOperationKind::kOffset));
    REQUIRE(is_deferred_mapping_operation(MappingOperationKind::kUnitConvert));
    REQUIRE(is_deferred_mapping_operation(MappingOperationKind::kSlice));
    REQUIRE(is_deferred_mapping_operation(MappingOperationKind::kReshape));
    REQUIRE(is_deferred_mapping_operation(MappingOperationKind::kMerge));
    REQUIRE(is_deferred_mapping_operation(MappingOperationKind::kSplit));
    REQUIRE_FALSE(mapping_operation_requires_argument(MappingOperationKind::kRename));
    REQUIRE(mapping_operation_requires_argument(MappingOperationKind::kSelect));
    REQUIRE(mapping_operation_requires_argument(MappingOperationKind::kDefaultValue));
    REQUIRE(mapping_operation_requires_argument(MappingOperationKind::kScale));
    REQUIRE(mapping_operation_requires_argument(MappingOperationKind::kOffset));

    FieldBinding binding;
    binding.target_field = "threshold_db";
    binding.source = BindingSource::upstream_field("processor", "metrics.threshold");
    binding.mapping.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kRename,
        .argument = "",
    });
    binding.mapping.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kSelect,
        .argument = "metrics.threshold",
    });
    binding.mapping.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kDefaultValue,
        .argument = "0.0",
    });
    binding.mapping.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kScale,
        .argument = "2.5",
    });
    binding.mapping.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kOffset,
        .argument = "-3.0",
    });

    REQUIRE(binding.validate(detector_input_schema()).ok());
    auto parsed = FieldBinding::from_json(binding.to_json());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value() == binding);

    MappingExpression unknown;
    unknown.operations.push_back(MappingOperation{});
    auto unknown_result = unknown.validate();
    REQUIRE_FALSE(unknown_result.ok());
    REQUIRE(has_code(unknown_result, "OO-CONTRACT-MAPPING-001"));

    MappingExpression deferred;
    deferred.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kUnitConvert,
        .argument = "dB->Pa",
    });
    auto deferred_result = deferred.validate();
    REQUIRE_FALSE(deferred_result.ok());
    REQUIRE(has_code(deferred_result, "OO-CONTRACT-MAPPING-002"));

    MappingExpression missing_argument;
    missing_argument.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kSelect,
        .argument = "",
    });
    auto missing_argument_result = missing_argument.validate();
    REQUIRE_FALSE(missing_argument_result.ok());
    REQUIRE(has_code(missing_argument_result, "OO-CONTRACT-MAPPING-003"));

    MappingExpression invalid_number;
    invalid_number.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kScale,
        .argument = "12dB",
    });
    invalid_number.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kOffset,
        .argument = "nan",
    });
    auto invalid_number_result = invalid_number.validate();
    REQUIRE_FALSE(invalid_number_result.ok());
    REQUIRE(has_code(invalid_number_result, "OO-CONTRACT-MAPPING-004"));

    std::string nul_argument = "metrics";
    nul_argument.push_back('\0');
    nul_argument += ".threshold";
    MappingExpression nul;
    nul.operations.push_back(MappingOperation{
        .kind = MappingOperationKind::kSelect,
        .argument = nul_argument,
    });
    auto nul_result = nul.validate();
    REQUIRE_FALSE(nul_result.ok());
    REQUIRE(has_code(nul_result, "OO-CONTRACT-MAPPING-005"));
}

TEST_CASE("AdapterRegistry treats official and third-party adapters as first-class modules",
          "[contracts][unit][m13]") {
    AdapterManifest official;
    official.adapter_id = "openocean.adapter.tensor_grid_to_samples";
    official.version = "1.0.0";
    official.input_schema_id = "vendor.compute.tensor_field.v1";
    official.output_schema_id = "vendor.detector.input.v1";
    official.lossy = true;
    official.requires_confirmation = true;

    AdapterManifest vendor;
    vendor.adapter_id = "vendor.fast.tensor_grid_to_samples";
    vendor.version = "2.0.0";
    vendor.input_schema_id = "vendor.compute.tensor_field.v1";
    vendor.output_schema_id = "vendor.detector.input.v1";
    vendor.lossy = false;

    AdapterRegistry registry;
    REQUIRE(registry.register_adapter(official).ok());
    REQUIRE(registry.register_adapter(vendor).ok());

    const auto matches =
        registry.find_adapters("vendor.compute.tensor_field.v1", "vendor.detector.input.v1");
    REQUIRE(matches.size() == 2);
    REQUIRE(matches[0]->adapter_id == "openocean.adapter.tensor_grid_to_samples");
    REQUIRE(matches[1]->adapter_id == "vendor.fast.tensor_grid_to_samples");
    REQUIRE(registry.find_by_id("vendor.fast.tensor_grid_to_samples") != nullptr);
    REQUIRE(registry.find_by_id("missing") == nullptr);

    auto parsed = AdapterManifest::from_json(official.to_json());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value() == official);
    REQUIRE_FALSE(AdapterManifest::from_json("{").ok());

    auto duplicate = registry.register_adapter(vendor);
    REQUIRE_FALSE(duplicate.ok());
    REQUIRE(has_code(duplicate, "OO-CONTRACT-ADAPTER-006"));

    AdapterManifest invalid;
    invalid.input_schema_id = "same.schema.v1";
    invalid.output_schema_id = "same.schema.v1";
    invalid.lossy = true;
    const auto invalid_manifest = invalid.validate();
    REQUIRE_FALSE(invalid_manifest.ok());
    REQUIRE(has_code(invalid_manifest, "OO-CONTRACT-ADAPTER-001"));
    REQUIRE(has_code(invalid_manifest, "OO-CONTRACT-ADAPTER-002"));
    REQUIRE(has_code(invalid_manifest, "OO-CONTRACT-ADAPTER-005"));
}

TEST_CASE("ContractDryRun reports direct, adapter, lossy-confirmation, and reject outcomes",
          "[contracts][unit][m13][defensive]") {
    AdapterManifest lossy;
    lossy.adapter_id = "community.lossy.energy_view";
    lossy.version = "1.0.0";
    lossy.input_schema_id = "vendor.tl_field.v1";
    lossy.output_schema_id = "vendor.energy_detector.input.v1";
    lossy.lossy = true;
    lossy.requires_confirmation = true;

    AdapterRegistry registry;
    REQUIRE(registry.register_adapter(lossy).ok());

    auto direct =
        dry_run_connection("vendor.detector.input.v1", "vendor.detector.input.v1", registry, false);
    REQUIRE(direct.status == ContractDryRunStatus::kDirectBinding);

    auto lossy_result = dry_run_connection("vendor.tl_field.v1", "vendor.energy_detector.input.v1",
                                           registry, false);
    REQUIRE(lossy_result.status == ContractDryRunStatus::kLossyNeedsConfirmation);
    REQUIRE(lossy_result.adapter != nullptr);

    auto confirmed =
        dry_run_connection("vendor.tl_field.v1", "vendor.energy_detector.input.v1", registry, true);
    REQUIRE(confirmed.status == ContractDryRunStatus::kAdapterAvailable);

    auto rejected =
        dry_run_connection("vendor.custom.v1", "vendor.detector.input.v1", registry, false);
    REQUIRE(rejected.status == ContractDryRunStatus::kRejected);
    REQUIRE(has_code(rejected.validation, "OO-CONTRACT-DRYRUN-001"));

    auto missing_schema = dry_run_connection("", "vendor.detector.input.v1", registry, false);
    REQUIRE(missing_schema.status == ContractDryRunStatus::kRejected);
    REQUIRE(has_code(missing_schema.validation, "OO-CONTRACT-DRYRUN-002"));
}

TEST_CASE("Snapshot attributes expose binding and adapter provenance facts",
          "[contracts][unit][m13][audit]") {
    FieldBinding binding;
    binding.target_field = "tensor_samples";
    binding.source = BindingSource::upstream_field("producer_node", "tensor_grid");
    MappingOperation select_receiver;
    select_receiver.kind = MappingOperationKind::kSelect;
    select_receiver.argument = "receiver_index=3";
    binding.mapping.operations.push_back(select_receiver);

    const auto binding_attrs = binding.to_snapshot_attributes("binding.0");
    REQUIRE(binding_attrs.at("binding.0.target_field") == "tensor_samples");
    REQUIRE(binding_attrs.at("binding.0.source_type") == "upstream_field");
    REQUIRE(binding_attrs.at("binding.0.source_node_id") == "producer_node");
    REQUIRE(binding_attrs.at("binding.0.source_field_path") == "tensor_grid");
    REQUIRE(binding_attrs.at("binding.0.mapping_operation_count") == "1");
    REQUIRE(binding_attrs.at("binding.0.mapping.0.kind") == "select");
    REQUIRE(binding_attrs.at("binding.0.mapping.0.argument") == "receiver_index=3");

    AdapterManifest adapter;
    adapter.adapter_id = "community.tensor_grid_to_detector";
    adapter.version = "1.2.0";
    adapter.input_schema_id = "vendor.compute.tensor_field.v1";
    adapter.output_schema_id = "vendor.detector.input.v1";
    adapter.lossy = true;
    adapter.requires_confirmation = true;
    adapter.physical_assumptions = {"resampling uses the nearest source point"};

    const auto adapter_attrs = adapter.to_snapshot_attributes("adapter.0");
    REQUIRE(adapter_attrs.at("adapter.0.adapter_id") == "community.tensor_grid_to_detector");
    REQUIRE(adapter_attrs.at("adapter.0.version") == "1.2.0");
    REQUIRE(adapter_attrs.at("adapter.0.input_schema_id") == "vendor.compute.tensor_field.v1");
    REQUIRE(adapter_attrs.at("adapter.0.output_schema_id") == "vendor.detector.input.v1");
    REQUIRE(adapter_attrs.at("adapter.0.lossy") == "true");
    REQUIRE(adapter_attrs.at("adapter.0.requires_confirmation") == "true");
    REQUIRE(adapter_attrs.at("adapter.0.physical_assumption_count") == "1");
}

TEST_CASE("AuditReport records trace audit separately from semantic audit",
          "[contracts][unit][m13][audit]") {
    auto report = AuditReport::trace_passed(tensor_artifact());
    REQUIRE(report.trace_status == AuditStatus::kPassed);
    REQUIRE(report.semantic_status == AuditStatus::kUnavailable);

    const auto attrs = report.to_snapshot_attributes("artifact.output");
    REQUIRE(attrs.at("artifact.output.trace_audit") == "passed");
    REQUIRE(attrs.at("artifact.output.semantic_audit") == "unavailable");
    REQUIRE(attrs.at("artifact.output.schema_id") == "vendor.compute.tensor_field.v1");
    REQUIRE(attrs.at("artifact.output.artifact_uri") == "artifact://run/pe-tensor.bin");
    REQUIRE(attrs.at("artifact.output.size_bytes") == "4096");
    REQUIRE(attrs.at("artifact.output.producer_plugin_version") == "2.1.0");

    auto parsed = AuditReport::from_json(report.to_json());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value() == report);
    REQUIRE_FALSE(AuditReport::from_json("{").ok());
}

TEST_CASE("ArtifactRef and AuditReport parse partial and diagnostic payloads defensively",
          "[contracts][unit][m13][audit][defensive]") {
    REQUIRE_FALSE(ArtifactRef::from_json("[]").ok());
    auto partial = ArtifactRef::from_json(R"({"size_bytes":0})");
    REQUIRE(partial.ok());
    REQUIRE_FALSE(partial.value().validate().ok());

    auto report = AuditReport::trace_passed(tensor_artifact());
    report.semantic_status = AuditStatus::kFailed;
    report.diagnostics.push_back(
        diagnostics::Diagnostic::error("OO-AUDIT-001", "semantic mismatch"));
    auto parsed = AuditReport::from_json(report.to_json());
    REQUIRE(parsed.ok());
    REQUIRE(parsed.value() == report);
    REQUIRE(audit_status_from_string("passed") == AuditStatus::kPassed);
    REQUIRE(audit_status_from_string("failed") == AuditStatus::kFailed);
    REQUIRE(audit_status_from_string("unavailable") == AuditStatus::kUnavailable);
    REQUIRE(audit_status_from_string("other") == AuditStatus::kUnknown);
    REQUIRE(to_string(AuditStatus::kUnknown) == "unknown");
}

TEST_CASE("FieldBinding enum conversion and equality are stable",
          "[contracts][unit][m16][defensive]") {
    REQUIRE(to_string(BindingSourceType::kUpstreamField) == "upstream_field");
    REQUIRE(to_string(BindingSourceType::kFixedValue) == "fixed_value");
    REQUIRE(to_string(BindingSourceType::kGraphParam) == "graph_param");
    REQUIRE(to_string(BindingSourceType::kRuntimeParam) == "runtime_param");
    REQUIRE(to_string(BindingSourceType::kAdapterOutput) == "adapter_output");
    REQUIRE(to_string(BindingSourceType::kUnknown) == "unknown");

    REQUIRE(binding_source_type_from_string("upstream_field") == BindingSourceType::kUpstreamField);
    REQUIRE(binding_source_type_from_string("fixed_value") == BindingSourceType::kFixedValue);
    REQUIRE(binding_source_type_from_string("graph_param") == BindingSourceType::kGraphParam);
    REQUIRE(binding_source_type_from_string("runtime_param") == BindingSourceType::kRuntimeParam);
    REQUIRE(binding_source_type_from_string("adapter_output") == BindingSourceType::kAdapterOutput);
    REQUIRE(binding_source_type_from_string("bad") == BindingSourceType::kUnknown);

    REQUIRE(mapping_operation_kind_from_string("rename") == MappingOperationKind::kRename);
    REQUIRE(mapping_operation_kind_from_string("select") == MappingOperationKind::kSelect);
    REQUIRE(mapping_operation_kind_from_string("slice") == MappingOperationKind::kSlice);
    REQUIRE(mapping_operation_kind_from_string("reshape") == MappingOperationKind::kReshape);
    REQUIRE(mapping_operation_kind_from_string("unit_convert") ==
            MappingOperationKind::kUnitConvert);
    REQUIRE(mapping_operation_kind_from_string("scale") == MappingOperationKind::kScale);
    REQUIRE(mapping_operation_kind_from_string("offset") == MappingOperationKind::kOffset);
    REQUIRE(mapping_operation_kind_from_string("default_value") ==
            MappingOperationKind::kDefaultValue);
    REQUIRE(mapping_operation_kind_from_string("merge") == MappingOperationKind::kMerge);
    REQUIRE(mapping_operation_kind_from_string("split") == MappingOperationKind::kSplit);
    REQUIRE(mapping_operation_kind_from_string("bad") == MappingOperationKind::kUnknown);

    REQUIRE(to_string(MappingOperationKind::kRename) == "rename");
    REQUIRE(to_string(MappingOperationKind::kSelect) == "select");
    REQUIRE(to_string(MappingOperationKind::kSlice) == "slice");
    REQUIRE(to_string(MappingOperationKind::kReshape) == "reshape");
    REQUIRE(to_string(MappingOperationKind::kUnitConvert) == "unit_convert");
    REQUIRE(to_string(MappingOperationKind::kScale) == "scale");
    REQUIRE(to_string(MappingOperationKind::kOffset) == "offset");
    REQUIRE(to_string(MappingOperationKind::kDefaultValue) == "default_value");
    REQUIRE(to_string(MappingOperationKind::kMerge) == "merge");
    REQUIRE(to_string(MappingOperationKind::kSplit) == "split");
    REQUIRE(to_string(MappingOperationKind::kUnknown) == "unknown");

    const auto fixed_a = BindingSource::fixed_value("1");
    const auto fixed_b = BindingSource::fixed_value("2");
    REQUIRE(fixed_a == BindingSource::fixed_value("1"));
    REQUIRE(fixed_a != fixed_b);

    MappingOperation op{.kind = MappingOperationKind::kScale, .argument = "2"};
    REQUIRE(op == MappingOperation{.kind = MappingOperationKind::kScale, .argument = "2"});
    REQUIRE(op != MappingOperation{.kind = MappingOperationKind::kOffset, .argument = "2"});

    FieldBinding lhs;
    lhs.target_field = "threshold_db";
    lhs.source = fixed_a;
    FieldBinding rhs = lhs;
    REQUIRE(lhs == rhs);
    rhs.target_field = "sample_rate_hz";
    REQUIRE(lhs != rhs);
}

TEST_CASE("Contract JSON parsers reject malformed field types without terminating",
          "[contracts][defensive]") {
    for (const auto* text : {R"({"adapter_id":5})", R"({"physical_assumptions":[1]})",
                             R"({"physical_assumptions":false})"})
        REQUIRE(AdapterManifest::from_json(text).is_error());
    for (const auto* text :
         {R"({"target_field":5})", R"({"source":[]})", R"({"mapping":{}})", R"({"mapping":[3]})"})
        REQUIRE(FieldBinding::from_json(text).is_error());
    for (const auto* text : {R"({"schema_id":5})", R"({"fields":{}})", R"({"fields":[3]})",
                             R"({"fields":[{"id":"a","shape":["bad"]}]})"})
        REQUIRE(PayloadSchema::from_json(text).is_error());
}

TEST_CASE("Prepared binding paths preserve literal dotted keys and numeric array indices",
          "[contracts][structured]") {
    PayloadSchema schema;
    schema.schema_id = "test.schema";
    schema.schema_version = "1.0.0";
    FieldSchema field;
    field.id = "legacy-dotted";
    field.type = PayloadValueType::kFloat64;
    field.path = core::FieldPath::from_json(nlohmann::json::array({"a.b", 0})).value();
    schema.fields.push_back(field);
    FieldBinding binding;
    binding.target_path = *field.path;
    binding.source = BindingSource::fixed_value_object(nlohmann::json("[1,2]"));
    REQUIRE(binding.validate(schema).ok());
    REQUIRE(prepare_binding_paths(binding, nullptr, &schema).ok());
    REQUIRE(binding.source.literal.has_value());
    CHECK(binding.source.literal->is_string());
    auto roundtrip = FieldBinding::from_json_value(binding.to_json_value());
    REQUIRE(roundtrip.ok());
    CHECK(roundtrip.value() == binding);
    auto schema_roundtrip = PayloadSchema::from_json_object(schema.to_json_object());
    REQUIRE(schema_roundtrip.ok());
    CHECK(schema_roundtrip.value() == schema);
    auto duplicate = binding.to_json_value();
    duplicate["target_field"] = "a.b.0";
    CHECK_FALSE(FieldBinding::from_json_value(duplicate).ok());
}

TEST_CASE("Compiler preparation validates legacy numeric and malformed literal arguments",
          "[contracts][structured]") {
    FieldBinding binding;
    binding.target_field = "out";
    binding.source = BindingSource::fixed_value("{broken");
    CHECK_FALSE(prepare_binding_paths(binding).ok());
    binding.source = BindingSource::fixed_value_object(1);
    binding.mapping.operations = {{MappingOperationKind::kScale, "1e999"}};
    CHECK_FALSE(prepare_binding_paths(binding).ok());
    binding.mapping.operations = {{MappingOperationKind::kScale, "2.5"}};
    REQUIRE(prepare_binding_paths(binding).ok());
    CHECK(binding.mapping.operations.front().argument.empty());
    CHECK(binding.mapping.operations.front().argument_value == nlohmann::json(2.5));
}
