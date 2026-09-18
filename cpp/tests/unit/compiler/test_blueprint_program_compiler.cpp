#include <catch2/catch_test_macros.hpp>
#include <map>

#include "openocean/compiler/blueprint_program_compiler.hpp"

namespace {
using namespace openocean;

project::AssetId id(std::string_view value) { return project::AssetId::parse(value).value(); }

project::BlueprintAsset asset(std::string_view uuid, std::string type,
                              blueprint::CallableKind kind = blueprint::CallableKind::kNone) {
    project::BlueprintAsset value;
    value.asset_id = id(uuid);
    value.asset_type = std::move(type);
    value.display_name = value.asset_type;
    blueprint::Graph graph;
    graph.id = value.asset_id.value();
    auto document = blueprint::BlueprintDocument::from_graph(std::move(graph));
    REQUIRE(document.ok());
    value.document = std::move(document).value();
    if (kind != blueprint::CallableKind::kNone) {
        value.language.callable.kind = kind;
        value.language.callable.signature_id = value.asset_id.value();
    }
    return value;
}

void add_language_node(project::BlueprintAsset& asset, std::string node_id,
                       blueprint::LanguageNodeKind kind, std::string target = {}) {
    blueprint::Node node;
    node.id = std::move(node_id);
    node.manifest_node_id = "Builtin.Language";
    node.language.kind = kind;
    node.language.target_asset_id = std::move(target);
    REQUIRE(asset.document.graph.add_node(std::move(node)));
    REQUIRE(asset.document.refresh_content_digest().ok());
}

project::AssetRegistry registry_for(
    const std::map<project::AssetId, project::BlueprintAsset>& assets) {
    project::AssetRegistry registry;
    std::size_t index = 0;
    for (const auto& [asset_id, value] : assets) {
        project::AssetRegistryEntry entry;
        entry.asset_id = asset_id;
        entry.relative_path = "Assets/Blueprints/asset" + std::to_string(index++) + ".oobp.json";
        entry.asset_type = value.asset_type;
        entry.document_digest = value.document.content_digest;
        entry.revision = value.document.revision;
        for (const auto& dependency : value.dependencies)
            entry.dependencies.push_back(dependency.asset_id);
        REQUIRE(registry.insert(std::move(entry)).ok());
    }
    return registry;
}

compiler::CompileOptions permissive_options() {
    compiler::CompileOptions options;
    options.require_registered_pin_types = false;
    options.require_external_input_adapters = false;
    options.enforce_streaming_contracts = false;
    return options;
}
}  // namespace

TEST_CASE("program compiler resolves nested function assets into ExecutionPlan v3",
          "[language][compiler][unit]") {
    auto root = asset("11111111-1111-4111-8111-111111111111", "workflow_blueprint");
    auto middle = asset("22222222-2222-4222-8222-222222222222", "function_blueprint",
                        blueprint::CallableKind::kProcedure);
    auto leaf = asset("33333333-3333-4333-8333-333333333333", "function_blueprint",
                      blueprint::CallableKind::kPureFunction);
    add_language_node(middle, "entry", blueprint::LanguageNodeKind::kEntry);
    add_language_node(middle, "call.leaf", blueprint::LanguageNodeKind::kCall,
                      leaf.asset_id.value());
    add_language_node(middle, "return", blueprint::LanguageNodeKind::kReturn);
    add_language_node(leaf, "entry", blueprint::LanguageNodeKind::kEntry);
    add_language_node(leaf, "return", blueprint::LanguageNodeKind::kReturn);
    add_language_node(root, "call.middle", blueprint::LanguageNodeKind::kCall,
                      middle.asset_id.value());
    root.dependencies.push_back({middle.asset_id, std::string("function_blueprint"), std::nullopt});
    middle.dependencies.push_back({leaf.asset_id, std::string("function_blueprint"), std::nullopt});

    std::map<project::AssetId, project::BlueprintAsset> assets{
        {root.asset_id, root}, {middle.asset_id, middle}, {leaf.asset_id, leaf}};
    const auto registry = registry_for(assets);
    compiler::BlueprintProgramCompiler compiler;
    const auto result = compiler.compile(
        root, registry,
        [&](const project::AssetId& asset_id) -> Result<project::BlueprintAsset> {
            const auto found = assets.find(asset_id);
            if (found == assets.end())
                return Result<project::BlueprintAsset>::Error(ErrorCode::kFileNotFound, "missing");
            return Result<project::BlueprintAsset>::Ok(found->second);
        },
        permissive_options());
    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    CHECK(result.plan->version == 3);
    CHECK(result.plan->language.callables.size() == 2);
    CHECK(result.plan->language.call_sites.size() == 2);
    CHECK_FALSE(result.plan->language.digest.empty());
}

TEST_CASE("program compiler rejects direct recursion before runtime",
          "[language][compiler][defensive]") {
    auto recursive = asset("44444444-4444-4444-8444-444444444444", "function_blueprint",
                           blueprint::CallableKind::kProcedure);
    add_language_node(recursive, "entry", blueprint::LanguageNodeKind::kEntry);
    add_language_node(recursive, "call.self", blueprint::LanguageNodeKind::kCall,
                      recursive.asset_id.value());
    add_language_node(recursive, "return", blueprint::LanguageNodeKind::kReturn);
    std::map<project::AssetId, project::BlueprintAsset> assets{{recursive.asset_id, recursive}};
    const auto registry = registry_for(assets);
    compiler::BlueprintProgramCompiler compiler;
    const auto result = compiler.compile(
        recursive, registry,
        [&](const project::AssetId&) { return Result<project::BlueprintAsset>::Ok(recursive); },
        permissive_options());
    CHECK_FALSE(result.ok());
}

TEST_CASE("program compiler preserves explicitly external composite call targets",
          "[language][compiler][composite]") {
    auto root = asset("12121212-1212-4212-8212-121212121212", "workflow_blueprint");
    const std::string external_asset = "34343434-3434-4434-8434-343434343434";
    add_language_node(root, "call.composite", blueprint::LanguageNodeKind::kCall, external_asset);
    std::map<project::AssetId, project::BlueprintAsset> assets{{root.asset_id, root}};
    const auto registry = registry_for(assets);
    compiler::BlueprintProgramCompiler compiler;
    const auto result = compiler.compile(root, registry,
                                         [&](const project::AssetId&) {
                                             return Result<project::BlueprintAsset>::Error(
                                                 ErrorCode::kPluginNotFound,
                                                 "external target must not use project resolver");
                                         },
                                         permissive_options(), {external_asset});
    REQUIRE(result.ok());
    REQUIRE(result.plan.has_value());
    REQUIRE(result.plan->language.call_sites.size() == 1);
    CHECK(result.plan->language.call_sites.front().target_asset_id == external_asset);
    const auto node =
        std::find_if(result.plan->nodes.begin(), result.plan->nodes.end(),
                     [](const auto& item) { return item.node_id == "call.composite"; });
    REQUIRE(node != result.plan->nodes.end());
    CHECK(node->language.target_asset_id == external_asset);
}

TEST_CASE("program compiler statically binds interfaces and rejects signature drift",
          "[language][compiler][interface]") {
    auto root = asset("55555555-5555-4555-8555-555555555555", "workflow_blueprint");
    auto iface = asset("66666666-6666-4666-8666-666666666666", "blueprint_interface");
    auto implementation = asset("77777777-7777-4777-8777-777777777777", "function_blueprint",
                                blueprint::CallableKind::kProcedure);
    implementation.language.callable.signature_id = "service.run";
    iface.language.interface_methods.push_back({.method_id = "run",
                                                .kind = blueprint::InterfaceMethodKind::kFunction,
                                                .signature = implementation.language.callable});
    root.language.interface_bindings.push_back(
        {iface.asset_id.value(), "run", implementation.asset_id.value()});
    blueprint::Node call;
    call.id = "interface.call";
    call.manifest_node_id = "Builtin.Language";
    call.language.kind = blueprint::LanguageNodeKind::kInterfaceCall;
    call.language.interface_asset_id = iface.asset_id.value();
    call.language.method_id = "run";
    REQUIRE(root.document.graph.add_node(call));
    REQUIRE(root.document.refresh_content_digest().ok());
    add_language_node(implementation, "entry", blueprint::LanguageNodeKind::kEntry);
    add_language_node(implementation, "return", blueprint::LanguageNodeKind::kReturn);
    root.dependencies.push_back({iface.asset_id, std::string("blueprint_interface"), std::nullopt});
    root.dependencies.push_back(
        {implementation.asset_id, std::string("function_blueprint"), std::nullopt});
    std::map<project::AssetId, project::BlueprintAsset> assets{
        {root.asset_id, root}, {iface.asset_id, iface}, {implementation.asset_id, implementation}};
    auto compile = [&](const project::BlueprintAsset& candidate) {
        auto copy = assets;
        copy[candidate.asset_id] = candidate;
        const auto registry = registry_for(copy);
        compiler::BlueprintProgramCompiler compiler;
        return compiler.compile(
            candidate, registry,
            [&](const project::AssetId& asset_id) {
                return Result<project::BlueprintAsset>::Ok(copy.at(asset_id));
            },
            permissive_options());
    };
    auto valid = compile(root);
    REQUIRE(valid.ok());
    REQUIRE(valid.plan->language.interface_bindings.size() == 1);
    CHECK(valid.plan->nodes.front().language.target_asset_id == implementation.asset_id.value());

    auto drifted = implementation;
    drifted.language.callable.signature_id = "different";
    REQUIRE(drifted.document.refresh_content_digest().ok());
    assets[implementation.asset_id] = drifted;
    const auto registry = registry_for(assets);
    compiler::BlueprintProgramCompiler compiler;
    auto invalid = compiler.compile(
        root, registry,
        [&](const project::AssetId& asset_id) {
            return Result<project::BlueprintAsset>::Ok(assets.at(asset_id));
        },
        permissive_options());
    CHECK_FALSE(invalid.ok());
}

TEST_CASE("program compiler rewrites interface calls inside compiled functions",
          "[language][compiler][interface][defensive]") {
    auto root = asset("88888888-8888-4888-8888-888888888888", "workflow_blueprint");
    auto caller = asset("99999999-9999-4999-8999-999999999999", "function_blueprint",
                        blueprint::CallableKind::kProcedure);
    auto iface = asset("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa", "blueprint_interface");
    auto implementation = asset("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb", "function_blueprint",
                                blueprint::CallableKind::kProcedure);
    implementation.language.callable.signature_id = "nested.run";
    iface.language.interface_methods.push_back({.method_id = "run",
                                                .kind = blueprint::InterfaceMethodKind::kFunction,
                                                .signature = implementation.language.callable});
    root.language.interface_bindings.push_back(
        {iface.asset_id.value(), "run", implementation.asset_id.value()});
    add_language_node(root, "call.caller", blueprint::LanguageNodeKind::kCall,
                      caller.asset_id.value());
    add_language_node(caller, "entry", blueprint::LanguageNodeKind::kEntry);
    blueprint::Node interface_call;
    interface_call.id = "nested.interface.call";
    interface_call.manifest_node_id = "Builtin.Language";
    interface_call.language.kind = blueprint::LanguageNodeKind::kInterfaceCall;
    interface_call.language.interface_asset_id = iface.asset_id.value();
    interface_call.language.method_id = "run";
    REQUIRE(caller.document.graph.add_node(interface_call));
    REQUIRE(caller.document.refresh_content_digest().ok());
    add_language_node(caller, "return", blueprint::LanguageNodeKind::kReturn);
    add_language_node(implementation, "entry", blueprint::LanguageNodeKind::kEntry);
    add_language_node(implementation, "return", blueprint::LanguageNodeKind::kReturn);
    std::map<project::AssetId, project::BlueprintAsset> assets{
        {root.asset_id, root},
        {caller.asset_id, caller},
        {iface.asset_id, iface},
        {implementation.asset_id, implementation}};
    const auto registry = registry_for(assets);
    compiler::BlueprintProgramCompiler compiler;
    const auto result = compiler.compile(
        root, registry,
        [&](const project::AssetId& asset_id) {
            return Result<project::BlueprintAsset>::Ok(assets.at(asset_id));
        },
        permissive_options());
    REQUIRE(result.ok());
    const auto compiled =
        std::find_if(result.plan->language.callables.begin(), result.plan->language.callables.end(),
                     [&](const auto& value) { return value.asset_id == caller.asset_id.value(); });
    REQUIRE(compiled != result.plan->language.callables.end());
    const auto nested =
        std::find_if(compiled->nodes.begin(), compiled->nodes.end(),
                     [](const auto& value) { return value.node_id == "nested.interface.call"; });
    REQUIRE(nested != compiled->nodes.end());
    CHECK(nested->language.target_asset_id == implementation.asset_id.value());
}

TEST_CASE("call closure resolves diamond dependencies once and rejects identity substitution",
          "[language][compiler][defensive]") {
    auto root = asset("11111111-1111-4111-8111-111111111111", "workflow_blueprint");
    auto middle = asset("22222222-2222-4222-8222-222222222222", "function_blueprint",
                        blueprint::CallableKind::kProcedure);
    auto leaf = asset("33333333-3333-4333-8333-333333333333", "function_blueprint",
                      blueprint::CallableKind::kProcedure);
    for (auto* target : {&middle, &leaf}) {
        add_language_node(*target, "entry", blueprint::LanguageNodeKind::kEntry);
        add_language_node(*target, "return", blueprint::LanguageNodeKind::kReturn);
    }
    add_language_node(root, "middle", blueprint::LanguageNodeKind::kCall, middle.asset_id.value());
    add_language_node(root, "leaf", blueprint::LanguageNodeKind::kCall, leaf.asset_id.value());
    add_language_node(middle, "leaf", blueprint::LanguageNodeKind::kCall, leaf.asset_id.value());
    std::map<project::AssetId, project::BlueprintAsset> assets{
        {root.asset_id, root}, {middle.asset_id, middle}, {leaf.asset_id, leaf}};
    auto registry = registry_for(assets);
    std::map<project::AssetId, unsigned> resolutions;
    auto result = compiler::BlueprintProgramCompiler{}.compile(
        root, registry,
        [&](const auto& target) {
            ++resolutions[target];
            return Result<project::BlueprintAsset>::Ok(assets.at(target));
        },
        permissive_options());
    REQUIRE(result.ok());
    CHECK(result.plan->language.callables.size() == 2);
    CHECK(resolutions[leaf.asset_id] == 1);
    result = compiler::BlueprintProgramCompiler{}.compile(
        root, registry,
        [&](const auto& target) {
            auto resolved = assets.at(target);
            resolved.asset_id = root.asset_id;
            return Result<project::BlueprintAsset>::Ok(resolved);
        },
        permissive_options());
    REQUIRE_FALSE(result.ok());
    CHECK(result.diagnostics.back().code == "OO-LANGUAGE-ASSET-002");
    CHECK(result.diagnostics.back().asset_id == root.asset_id.value());
    CHECK(result.diagnostics.back().field_path.find(root.asset_id.value()) != std::string::npos);
}

TEST_CASE("indirect recursion preserves the full asset call path",
          "[language][compiler][defensive]") {
    auto root = asset("11111111-1111-4111-8111-111111111111", "function_blueprint",
                      blueprint::CallableKind::kProcedure);
    auto child = asset("22222222-2222-4222-8222-222222222222", "function_blueprint",
                       blueprint::CallableKind::kProcedure);
    for (auto* target : {&root, &child}) {
        add_language_node(*target, "entry", blueprint::LanguageNodeKind::kEntry);
        add_language_node(*target, "return", blueprint::LanguageNodeKind::kReturn);
    }
    add_language_node(root, "call-child", blueprint::LanguageNodeKind::kCall,
                      child.asset_id.value());
    add_language_node(child, "call-root", blueprint::LanguageNodeKind::kCall,
                      root.asset_id.value());
    const std::map<project::AssetId, project::BlueprintAsset> assets{{root.asset_id, root},
                                                                     {child.asset_id, child}};
    const auto result = compiler::BlueprintProgramCompiler{}.compile(
        root, registry_for(assets),
        [&](const auto& target) { return Result<project::BlueprintAsset>::Ok(assets.at(target)); },
        permissive_options());
    REQUIRE_FALSE(result.ok());
    CHECK(result.diagnostics.back().code == "OO-LANGUAGE-RECURSION-001");
    CHECK(result.diagnostics.back().node_id == "call-root");
    CHECK(result.diagnostics.back().asset_id == child.asset_id.value());
    CHECK(result.diagnostics.back().call_site_path.empty());
    CHECK(result.diagnostics.back().field_path.find(child.asset_id.value()) != std::string::npos);
}

TEST_CASE("required callable return values need typed signature pins and bindings",
          "[language][compiler][defensive]") {
    auto root = asset("11111111-1111-4111-8111-111111111111", "workflow_blueprint");
    auto child = asset("22222222-2222-4222-8222-222222222222", "function_blueprint",
                       blueprint::CallableKind::kProcedure);
    add_language_node(child, "entry", blueprint::LanguageNodeKind::kEntry);
    add_language_node(child, "return", blueprint::LanguageNodeKind::kReturn);
    add_language_node(root, "call-child", blueprint::LanguageNodeKind::kCall,
                      child.asset_id.value());
    child.language.callable.parameters.push_back(
        {.id = "answer",
         .direction = blueprint::FunctionParameterDirection::kOutput,
         .schema_id = "schema.answer",
         .type_id = "int64",
         .required = true,
         .default_value = std::nullopt});
    auto compile = [&] {
        const std::map<project::AssetId, project::BlueprintAsset> assets{{root.asset_id, root},
                                                                         {child.asset_id, child}};
        return compiler::BlueprintProgramCompiler{}.compile(
            root, registry_for(assets),
            [&](const auto& target) {
                return Result<project::BlueprintAsset>::Ok(assets.at(target));
            },
            permissive_options());
    };
    auto result = compile();
    REQUIRE_FALSE(result.ok());
    CHECK(result.diagnostics.back().code == "OO-LANGUAGE-SIGNATURE-001");
    blueprint::Pin pin;
    pin.id = "answer";
    pin.direction = blueprint::PinDirection::kInput;
    pin.schema_id = "schema.answer";
    pin.type_id = "int64";
    child.document.graph.find_node("return")->inputs.push_back(pin);
    REQUIRE(child.document.refresh_content_digest().ok());
    result = compile();
    REQUIRE_FALSE(result.ok());
    CHECK(result.diagnostics.back().code == "OO-LANGUAGE-RETURN-001");
    CHECK(result.diagnostics.back().pin_id == "answer");
}

TEST_CASE("call closure depth is bounded before recursive compilation",
          "[language][compiler][defensive]") {
    std::vector<project::BlueprintAsset> chain;
    for (unsigned index = 0; index < 65; ++index) {
        const auto number = std::to_string(index + 1);
        chain.push_back(
            asset(std::string(8 - number.size(), '0') + number + "-1111-4111-8111-111111111111",
                  "function_blueprint", blueprint::CallableKind::kProcedure));
        add_language_node(chain.back(), "entry", blueprint::LanguageNodeKind::kEntry);
        add_language_node(chain.back(), "return", blueprint::LanguageNodeKind::kReturn);
    }
    for (std::size_t index = 0; index + 1 < chain.size(); ++index)
        add_language_node(chain[index], "call", blueprint::LanguageNodeKind::kCall,
                          chain[index + 1].asset_id.value());
    std::map<project::AssetId, project::BlueprintAsset> assets;
    for (const auto& value : chain) assets.emplace(value.asset_id, value);
    const auto result = compiler::BlueprintProgramCompiler{}.compile(
        chain.front(), registry_for(assets),
        [&](const auto& target) { return Result<project::BlueprintAsset>::Ok(assets.at(target)); },
        permissive_options());
    REQUIRE_FALSE(result.ok());
    CHECK(result.diagnostics.back().code == "OO-LANGUAGE-LIMIT-001");
    CHECK(result.diagnostics.back().field_path.find(chain.back().asset_id.value()) !=
          std::string::npos);
}

TEST_CASE("Callable closure charges reused definitions once and enforces aggregate nodes",
          "[compiler][performance]") {
    auto root = asset("11111111-1111-4111-8111-111111111111", "workflow_blueprint");
    auto leaf = asset("22222222-2222-4222-8222-222222222222", "function_blueprint",
                      blueprint::CallableKind::kPureFunction);
    add_language_node(leaf, "entry", blueprint::LanguageNodeKind::kEntry);
    add_language_node(leaf, "return", blueprint::LanguageNodeKind::kReturn);
    add_language_node(root, "first", blueprint::LanguageNodeKind::kCall, leaf.asset_id.value());
    add_language_node(root, "second", blueprint::LanguageNodeKind::kCall, leaf.asset_id.value());
    root.dependencies.push_back({leaf.asset_id, std::string("function_blueprint"), std::nullopt});
    std::map<project::AssetId, project::BlueprintAsset> assets{{root.asset_id, root},
                                                               {leaf.asset_id, leaf}};
    const auto registry = registry_for(assets);
    auto resolver = [&](const project::AssetId& key) {
        return Result<project::BlueprintAsset>::Ok(assets.at(key));
    };
    compiler::BlueprintProgramCompiler compiler;
    auto options = permissive_options();
    options.max_nodes = 4;
    REQUIRE(compiler.compile(root, registry, resolver, options).ok());
    options.max_nodes = 3;
    const auto rejected = compiler.compile(root, registry, resolver, options);
    REQUIRE_FALSE(rejected.ok());
    REQUIRE(std::any_of(
        rejected.diagnostics.begin(), rejected.diagnostics.end(),
        [](const auto& diagnostic) { return diagnostic.code == "OO-LANGUAGE-BUDGET"; }));
}
