# Structured interfaces G0

User-approved scope: Framework all modules/SDK/Service/Studio/Distribution + Domain-Marine and its worker bridge. External Field-Core/Field model implementation excluded. Baseline9ee152c. Implement internal typed values/keys/paths, JSON/YAML only at declared boundaries, preserve valid old REST/plugin/SDK source calls through explicit adapters. Invalid default-returning parsers may change to observable errors/remove noexcept. No historical binary C++ ABI promise.

## Shared contracts

- Foundation owns `openocean/io/json.hpp`: JsonParseOptions defaults16MiB/depth64/nodes1M, numeric policy signed vs signed-or-unsigned; Result<Json> parse_json(text,options={}), Json parse_json_or_throw(text,options={}). Underlying nlohmann SAX/callback; no hand-written secondary lexical scan. Value/Contracts delegate; YAML library handles syntax, quotes/tags/duplicates/cyclicaliases/budgets.
- Root owns `openocean/contracts/identifiers.hpp`: explicit Identifier<Tag> value objects with parse(), value(), empty(), comparison/hash. SessionId/RunId/GraphId/NodeId/PinId/PluginId/PackageId/SchemaId/TypeId/StateId/ManifestNodeId/FrameId/ActivationId/MethodId/OutcomeId/PluginVersion. Reuse existing AssetId. Default construction is an absent compatibility sentinel; validated required boundaries reject empty. No string implicit conversion.
- Root owns `openocean/core/field_path.hpp`: FieldPath holds vector<FieldPathSegment>; each segment variant<string,size_t> (object key or array index). Static parse_legacy_dot(text), from_json(Json array), root(), plus segments(), to_json(), legacy_dot(), read(Json), assign(Json,value,create_missing=false). JSON segmentarray strings and indices; dot parser boundaryonly. Compiler resolves legacy tokens against schemas then stores prepared paths. Literal dotted keys are represented by one string segment. Empty segmentarray means entireobject. Root supplies methods shortly.
- Runtime agent owns Endpoint/ExecutorKey/DataAddress/StateAddress/DebugBoundaryKey shapes and integration, using root identifiers and existing ContextAddress; keep ContextAddress in Runtime, not Contracts. Coordinate ExecutorKey details withroot before Process/Command registrationchanges. Exact plugin version identity stays textual strong value; parse SemVersion only where ordering/range semantics required.
- All existing public wire text fields retain dedicated DTO compatibility, not internal dict|string mixtures. Structured request fields and explicit capability; dual new+old representation rejected. Versioned atomic state migration, no auto-rebinding old plugin dependencies.

## Work ownership

Foundation agent: bounded JSON/YAML, Quantity/Coordinate/GeoPoint/Tensor metadata object codecs/Result APIs, real nested ParameterSet and regressioncases; small Contracts parse delegate. No root FieldPath/ID edits.
Runtime agent: Compiler/Runtime/Debugger/Observability structured keys, paths, nestedownership, checkpoint Hybrid5/Language2, semantic_identity.v3/cache namespace, regressioncases.
Product agent: AppHost typed domainrequests/handlers, Service structured state/DTOs/atomicmigration, Studio segmentpaths+handle registry+editing validation, OpenAPI consumers, regressioncases.
Root: shared IDs/FieldPath, Process/Command/SDK/SemVersion/Digest, global codec/legacy-boundary audit+gate, Marine typed handlers/native bridge, integration/docs.

## Required invariants

Functions own transformations; objects own lifecycle/resources. No second Runner/worker flow, no universal mutable Context. Preserve12module boundaries and source inventory. No whole-graph flattening, prefix-based frame ownership, delimiter-key caches or result manufacture on parse failure. Schema/Artifact/physical validators retain ownership. Public domain descriptors/raw hashes unchanged.

Identity upgrade is explicit: semantic_identity.v3 new cache space, Hybrid5/Language2; oldSnapshot readonly, oldcheckpoint rejected. Domain parameter/coordinate semantics and exact package hashes preserved for valid data. Ordinary JSON-looking strings stay strings; only explicit legacy adapters decode known old nestedstring representations.

## Validation/closure

Author negative/roundtrip/regression cases (JSONescaping/duplicates/range/budgets; YAMLquotes/aliases; coordinate/units; nestedparams/lifetime; delimiter/Unicode collisions; typedIDs; pathsarrays/dottedkeys/root; checkpoints/state/cancel; legacycompat; staleUI; handlercoverage). Compile/type/static/SDKconsumer only: tests, E2E, numerical/stress/soak execution deferred. No Verified/ProductionClosed. Each agent commits ownimplementation and concise evidence; root collects full candidate inventory classified replaced/boundary/standardformat/display/explicitexception and adds gate forbidding unregistered manualJSON/internalstringtransit/identityconcatenation.
