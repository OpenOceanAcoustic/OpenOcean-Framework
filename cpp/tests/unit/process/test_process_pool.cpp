#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <nlohmann/json.hpp>
#include <string>
#include <system_error>
#include <thread>

#include "openocean/artifact/artifact_transport.hpp"
#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/process/one_shot_process.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/wire/stable_abi.hpp"

using namespace openocean;
using namespace openocean::artifact;
using namespace openocean::process;
using namespace std::chrono_literals;

#ifndef OO_PROCESS_POOL_MOCK_WORKER_PATH
#define OO_PROCESS_POOL_MOCK_WORKER_PATH ""
#endif

namespace {

struct TempRoot {
    TempRoot() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("openocean_process_pool_" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }

    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }

    std::filesystem::path path;
};

ProcessPoolKey make_key(std::uint64_t generation = 7) {
    ProcessPoolKey key;
    key.plugin_id = "example.process.sum";
    key.plugin_version = "1.0.0";
    key.abi_version = "openocean.process.abi.v1";
    key.manifest_node_id = "sum_node";
    key.cache_identity = "cache.sum.v1";
    key.executable_digest = "sha256:test-worker";
    key.environment_fingerprint = "env:empty";
    key.generation = generation;
    return key;
}

ProcessPoolKey make_v2_key(std::uint64_t generation = 7) {
    auto key = make_key(generation);
    key.protocol_version = kProcessWorkerProtocolV2;
    key.cache_identity = "cache.sum.shared.v1";
    return key;
}

ProcessPoolKey make_v3_key(std::uint64_t generation = 7) {
    auto key = make_key(generation);
    key.protocol_version = kProcessWorkerProtocolV3;
    key.cache_identity = "cache.sum.stable.v1";
    return key;
}

ProcessWorkerSpec make_spec(const std::filesystem::path& root) {
    ProcessWorkerSpec spec;
    spec.executable = std::filesystem::path(OO_PROCESS_POOL_MOCK_WORKER_PATH);
    spec.pool_root = root;
    spec.protocol_version = kProcessWorkerProtocol;
    spec.cache_identity = "cache.sum.v1";
    spec.executable_digest = "sha256:test-worker";
    spec.environment_fingerprint = "env:empty";
    spec.init_timeout = 1000ms;
    spec.run_timeout = 1000ms;
    spec.control_timeout = 1000ms;
    spec.max_stdout_bytes = 32U * 1024U;
    spec.max_stderr_bytes = 8U * 1024U;
    spec.max_message_bytes = 32U * 1024U;
    return spec;
}

ProcessWorkerSpec make_v2_spec(const std::filesystem::path& root, SharedArtifactStore& store) {
    auto spec = make_spec(root);
    spec.protocol_version = kProcessWorkerProtocolV2;
    spec.cache_identity = "cache.sum.shared.v1";
    spec.shared_artifacts = &store;
    return spec;
}

ProcessWorkerSpec make_v3_spec(const std::filesystem::path& root) {
    auto spec = make_spec(root);
    spec.protocol_version = kProcessWorkerProtocolV3;
    spec.cache_identity = "cache.sum.stable.v1";
    return spec;
}

contracts::PayloadSchema stable_sum_schema() {
    contracts::PayloadSchema schema;
    schema.schema_id = "example.process.sum_request.v1";
    schema.schema_version = "1";
    contracts::FieldSchema lhs;
    lhs.id = "lhs";
    lhs.type = contracts::PayloadValueType::kFloat64;
    lhs.required = true;
    contracts::FieldSchema rhs;
    rhs.id = "rhs";
    rhs.type = contracts::PayloadValueType::kFloat64;
    rhs.required = true;
    schema.fields = {lhs, rhs};
    return schema;
}

ProcessRunRequest run_request(std::string id, nlohmann::json payload) {
    ProcessRunRequest request;
    request.request_id = std::move(id);
    request.run_id = "test-run";
    request.node_id = "sum_node";
    request.payload_json = payload.dump();
    request.timeout = 1000ms;
    return request;
}

void require_worker_available() {
    REQUIRE(std::string(OO_PROCESS_POOL_MOCK_WORKER_PATH).empty() == false);
    REQUIRE(std::filesystem::exists(OO_PROCESS_POOL_MOCK_WORKER_PATH));
}

}  // namespace

TEST_CASE("Process pool validates keys and worker specs", "[unit][process]") {
    require_worker_available();
    TempRoot root;

    auto key = make_key(1);
    auto changed_generation = make_key(2);
    REQUIRE(key.to_string() != changed_generation.to_string());
    REQUIRE(key != changed_generation);
    REQUIRE(key < changed_generation);
    REQUIRE(validate_process_pool_key(key).ok());

    key.plugin_id.clear();
    REQUIRE(validate_process_pool_key(key).code() == ErrorCode::kInvalidArgument);
    key = make_key(1);
    key.plugin_id = std::string("bad\0plugin", 10);
    REQUIRE(validate_process_pool_key(key).code() == ErrorCode::kInvalidArgument);
    key = make_key(1);
    key.protocol_version = "openocean.process_worker.v999";
    auto bad_key_status = validate_process_pool_key(key);
    REQUIRE(bad_key_status.code() == ErrorCode::kPluginVersionMismatch);
    REQUIRE(bad_key_status.suggestion().find("openocean.process_worker.v3") != std::string::npos);

    auto spec = make_spec(root.path);
    REQUIRE(validate_process_worker_spec(spec).ok());

    spec.executable.clear();
    REQUIRE(validate_process_worker_spec(spec).code() == ErrorCode::kInvalidArgument);
    spec = make_spec(root.path);
    spec.pool_root.clear();
    REQUIRE(validate_process_worker_spec(spec).field_path() == "pool_root");
    spec = make_spec(root.path);
    spec.pool_root = std::filesystem::path("..") / "pool";
    REQUIRE(validate_process_worker_spec(spec).field_path() == "pool_root");
    spec = make_spec(root.path);
    spec.protocol_version = "openocean.process_worker.v999";
    auto bad_spec_status = validate_process_worker_spec(spec);
    REQUIRE(bad_spec_status.code() == ErrorCode::kPluginVersionMismatch);
    REQUIRE(bad_spec_status.suggestion().find("openocean.process_worker.v3") != std::string::npos);
    spec = make_spec(root.path);
    spec.init_timeout = 0ms;
    REQUIRE(validate_process_worker_spec(spec).field_path() == "timeout");
    spec = make_spec(root.path);
    spec.run_timeout = std::chrono::hours(25);
    REQUIRE(validate_process_worker_spec(spec).field_path() == "timeout");
    spec = make_spec(root.path);
    spec.max_stderr_bytes = 0;
    REQUIRE(validate_process_worker_spec(spec).field_path() == "max_message_bytes");
    spec = make_spec(root.path);
    spec.environment["BAD=KEY"] = "value";
    REQUIRE(validate_process_worker_spec(spec).field_path() == "environment.BAD=KEY");
    spec = make_spec(root.path);
    spec.environment[""] = "value";
    REQUIRE(validate_process_worker_spec(spec).field_path() == "environment.");

    ProcessPoolPolicy policy;
    REQUIRE(validate_process_pool_policy(policy).ok());
    policy.max_workers = 0;
    REQUIRE(validate_process_pool_policy(policy).code() == ErrorCode::kInvalidArgument);
    policy = {};
    policy.lease_timeout = 0ms;
    REQUIRE(validate_process_pool_policy(policy).field_path() == "lease_timeout");
    policy = {};
    policy.lease_timeout = std::chrono::hours(25);
    REQUIRE(validate_process_pool_policy(policy).field_path() == "lease_timeout");
    policy = {};
    policy.max_requests_per_worker = 0;
    REQUIRE(validate_process_pool_policy(policy).field_path() == "max_requests_per_worker");
}

TEST_CASE("Process pool leases expose safe moved and invalid states",
          "[unit][process][defensive]") {
    require_worker_available();
    TempRoot root;

    WorkerLease invalid;
    REQUIRE_FALSE(invalid.valid());
    REQUIRE(invalid.worker_id().empty());
    REQUIRE(invalid.process_id() == 0);
    REQUIRE(invalid.request_count() == 0);
    auto invalid_run = invalid.run(run_request("invalid", {{"lhs", 1}, {"rhs", 1}}));
    REQUIRE_FALSE(invalid_run.ok());
    REQUIRE(invalid_run.status.code() == ErrorCode::kInvalidArgument);

    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = 250ms;
    policy.reset_after_run = true;
    ProcessPoolManager pool(policy);

    auto acquired = pool.acquire(make_key(), make_spec(root.path));
    REQUIRE(acquired.ok());
    WorkerLease moved(std::move(acquired.value()));
    REQUIRE(moved.valid());
    REQUIRE_FALSE(moved.worker_id().empty());
    REQUIRE(moved.process_id() != 0);
    REQUIRE(moved.request_count() == 0);

    WorkerLease assigned;
    assigned = std::move(moved);
    REQUIRE(assigned.valid());
    auto result = assigned.run(run_request("moved", {{"lhs", 3}, {"rhs", 4}}));
    REQUIRE(result.ok());
    REQUIRE(assigned.request_count() == 1);
    assigned.invalidate();
}

TEST_CASE("Process pool leases and reuses one healthy worker", "[unit][process]") {
    require_worker_available();
    TempRoot root;
    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = 250ms;
    policy.idle_ttl = 5s;
    policy.max_requests_per_worker = 8;
    policy.reset_after_run = true;

    ProcessPoolManager pool(policy);
    const auto key = make_key();
    const auto spec = make_spec(root.path);

    std::string first_worker;
    {
        auto lease = pool.acquire(key, spec);
        REQUIRE(lease.ok());
        REQUIRE_FALSE(lease.value().reused());
        auto result = lease.value().run(run_request("r1", {{"lhs", 1}, {"rhs", 1}}));
        REQUIRE(result.ok());
        REQUIRE(nlohmann::json::parse(result.payload_json).at("result") == 2);
        first_worker = result.worker_id;

        const auto attrs = process_pool_snapshot_attributes(key, result);
        REQUIRE(attrs.at("process.pool.enabled") == "true");
        REQUIRE(attrs.at("process.pool.generation") == "7");
        REQUIRE(attrs.at("process.worker.reused") == "false");
    }

    {
        auto lease = pool.acquire(key, spec);
        REQUIRE(lease.ok());
        REQUIRE(lease.value().reused());
        auto result = lease.value().run(run_request("r2", {{"lhs", 2}, {"rhs", 3}}));
        REQUIRE(result.ok());
        REQUIRE(result.worker_id == first_worker);
        REQUIRE(nlohmann::json::parse(result.payload_json).at("result") == 5);
        REQUIRE(result.reused_worker);
    }

    const auto stats = pool.stats();
    REQUIRE(stats.workers_started == 1);
    REQUIRE(stats.workers_reused == 1);
    REQUIRE(stats.leases_acquired == 2);
}

TEST_CASE("Process pool v2 mediates framework-owned shared artifacts", "[unit][process]") {
    require_worker_available();
    TempRoot root;
    SharedArtifactBudget budget;
    budget.max_total_bytes = 1024U * 1024U;
    budget.max_run_bytes = 512U * 1024U;
    budget.max_node_bytes = 256U * 1024U;
    SharedArtifactStore shared_store(budget, 19);

    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = 250ms;
    policy.idle_ttl = 5s;
    policy.max_requests_per_worker = 8;
    policy.reset_after_run = true;

    ProcessPoolManager pool(policy);
    const auto key = make_v2_key(19);
    const auto spec = make_v2_spec(root.path, shared_store);
    REQUIRE(validate_process_pool_key(key).ok());
    REQUIRE(validate_process_worker_spec(spec).ok());

    const std::string text = "openocean-shared";
    auto lease = pool.acquire(key, spec);
    REQUIRE(lease.ok());
    auto result =
        lease.value().run(run_request("shared-artifact", {{"mode", "shared_artifact"},
                                                          {"run_id", "run-shared"},
                                                          {"node_id", "sum_node"},
                                                          {"artifact_id", "shared_bytes"},
                                                          {"text", text},
                                                          {"digest", "sha256:mock-digest"}}));
    REQUIRE(result.ok());

    const auto payload = nlohmann::json::parse(result.payload_json);
    REQUIRE(payload.at("mode") == "shared_artifact");
    const auto descriptor_json = payload.at("descriptor").dump();
    auto descriptor = artifact_descriptor_from_json(descriptor_json);
    REQUIRE(descriptor.ok());
    REQUIRE(descriptor.value().transport.kind == ArtifactTransportKind::kSharedMemory);
    REQUIRE(descriptor.value().artifact.digest == "sha256:mock-digest");
    REQUIRE(descriptor.value().transport.attributes.at("generation") == "19");

    auto mapping = shared_store.map_for_read(descriptor.value());
    REQUIRE(mapping.ok());
    REQUIRE(mapping.value().size() == text.size());
    REQUIRE(std::memcmp(mapping.value().data(), text.data(), text.size()) == 0);

    const auto attrs = shared_artifact_snapshot_attributes(descriptor.value());
    REQUIRE(attrs.at("artifact.transport.kind") == "shared_memory");
    REQUIRE(attrs.at("artifact.digest") == "sha256:mock-digest");
    shared_store.shutdown();
}

TEST_CASE("Process pool v3 carries Stable ABI payload envelopes", "[unit][process]") {
    require_worker_available();
    TempRoot root;

    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = 250ms;
    policy.idle_ttl = 5s;
    policy.max_requests_per_worker = 8;
    policy.reset_after_run = true;

    const auto schema = stable_sum_schema();
    auto envelope =
        wire::make_inline_payload_envelope(schema, "SumRequest", R"({"lhs":1.0,"rhs":1.0})");
    REQUIRE(envelope.ok());
    const auto envelope_json =
        nlohmann::json::parse(wire::payload_envelope_to_json(envelope.value()));

    ProcessPoolManager pool(policy);
    const auto key = make_v3_key(23);
    const auto spec = make_v3_spec(root.path);
    REQUIRE(validate_process_pool_key(key).ok());
    REQUIRE(validate_process_worker_spec(spec).ok());

    auto lease = pool.acquire(key, spec);
    REQUIRE(lease.ok());
    auto result = lease.value().run(
        run_request("stable-envelope", {{"mode", "stable_envelope"}, {"envelope", envelope_json}}));
    REQUIRE(result.ok());
    const auto payload = nlohmann::json::parse(result.payload_json);
    REQUIRE(payload.at("mode") == "stable_envelope");
    REQUIRE(payload.at("stable_abi_version") == wire::kStableAbiVersion);
    REQUIRE(payload.at("encoding") == wire::kStablePayloadEncoding);
    REQUIRE(payload.at("schema_id") == schema.schema_id);
    REQUIRE(payload.at("schema_version") == schema.schema_version);
    REQUIRE(payload.at("interface_hash") == wire::interface_hash_for_schema(schema));
    REQUIRE(payload.at("payload_digest") ==
            wire::payload_digest_for_bytes(envelope.value().inline_payload));
    REQUIRE(payload.at("transport") == wire::kInlineBase64Transport);
}

TEST_CASE("Process pool returns structured lease timeout at worker limit", "[unit][process]") {
    require_worker_available();
    TempRoot root;
    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = 50ms;
    policy.reset_after_run = true;

    ProcessPoolManager pool(policy);
    const auto key = make_key();
    const auto spec = make_spec(root.path);

    {
        auto first = pool.acquire(key, spec);
        REQUIRE(first.ok());
        REQUIRE(pool.stats().active_leases == 1);
        REQUIRE(pool.stats().peak_active_leases == 1);

        auto second = pool.acquire(key, spec);
        REQUIRE(second.is_error());
        REQUIRE(second.status().code() == ErrorCode::kTimeout);
        REQUIRE(pool.stats().leases_timed_out == 1);
    }
    REQUIRE(pool.stats().active_leases == 0);
    REQUIRE(pool.stats().peak_active_leases == 1);
}

TEST_CASE("Process worker keeps request run and node identities distinct",
          "[unit][process][identity]") {
    require_worker_available();
    TempRoot root;
    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.reset_after_run = false;
    ProcessPoolManager pool(policy);
    auto lease = pool.acquire(make_key(), make_spec(root.path));
    REQUIRE(lease.ok());

    auto request = run_request("run-stable:node-activation:42", {{"mode", "request_identity"}});
    request.run_id = "run-stable";
    request.node_id = "node-activation";
    const auto result = lease.value().run(request);

    REQUIRE(result.ok());
    const auto identity = nlohmann::json::parse(result.payload_json);
    CHECK(identity.at("request_id") == "run-stable:node-activation:42");
    CHECK(identity.at("run_id") == "run-stable");
    CHECK(identity.at("node_id") == "node-activation");
}

TEST_CASE("Process pool uses a bounded worker directory identity for long keys",
          "[unit][process][path]") {
    require_worker_available();
    TempRoot root;
    auto key = make_key();
    key.cache_identity = std::string(300, 'c');
    auto spec = make_spec(root.path);
    spec.cache_identity = key.cache_identity;
    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    ProcessPoolManager pool(policy);
    auto lease = pool.acquire(key, spec);
    REQUIRE(lease.ok());
    std::vector<std::filesystem::path> children;
    for (const auto& entry : std::filesystem::directory_iterator(root.path)) {
        if (entry.is_directory()) children.push_back(entry.path().filename());
    }
    REQUIRE(children.size() == 1U);
    REQUIRE(children.front().string().size() <= 24U);
    lease.value() = WorkerLease{};
    pool.shutdown();
}

TEST_CASE("Process pool applies declared worker environment", "[unit][process][environment]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_spec(root.path);
    spec.environment["OPENOCEAN_TEST_ENV"] = "isolated-value";
    spec.environment_fingerprint = "env:test";
    auto key = make_key();
    key.environment_fingerprint = spec.environment_fingerprint;
    ProcessPoolManager pool;
    auto lease = pool.acquire(key, spec);
    REQUIRE(lease.ok());
    auto result = lease.value().run(
        run_request("environment", {{"mode", "echo_env"}, {"name", "OPENOCEAN_TEST_ENV"}}));
    REQUIRE(result.ok());
    REQUIRE(nlohmann::json::parse(result.payload_json).at("value") == "isolated-value");
}

TEST_CASE("Process pool destroys unsafe workers before reuse", "[unit][process]") {
    require_worker_available();

    SECTION("run timeout kills the worker") {
        TempRoot root;
        ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = 250ms;
        policy.reset_after_run = true;

        ProcessPoolManager pool(policy);
        auto spec = make_spec(root.path);
        spec.run_timeout = 50ms;
        const auto key = make_key();
        std::string bad_worker;
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            auto request = run_request("timeout", {{"mode", "sleep"}, {"ms", 500}});
            request.timeout = 50ms;
            auto result = lease.value().run(request);
            REQUIRE_FALSE(result.ok());
            REQUIRE(result.status.code() == ErrorCode::kTimeout);
            bad_worker = result.worker_id;
            REQUIRE(result.worker_destroyed);
        }
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            REQUIRE_FALSE(lease.value().reused());
            auto result = lease.value().run(run_request("fresh", {{"lhs", 4}, {"rhs", 6}}));
            REQUIRE(result.ok());
            REQUIRE(result.worker_id != bad_worker);
        }
        REQUIRE(pool.stats().run_timeouts == 1);
    }

    SECTION("request id mismatch kills the worker") {
        TempRoot root;
        ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = 250ms;
        policy.reset_after_run = true;

        ProcessPoolManager pool(policy);
        const auto key = make_key();
        const auto spec = make_spec(root.path);
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            auto result = lease.value().run(run_request("mismatch", {{"mode", "mismatch"}}));
            REQUIRE_FALSE(result.ok());
            REQUIRE(result.status.code() == ErrorCode::kInvalidArgument);
            REQUIRE(result.worker_destroyed);
        }
        REQUIRE(pool.stats().protocol_failures == 1);
    }

    SECTION("malformed worker JSON kills the worker") {
        TempRoot root;
        ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = 250ms;
        policy.reset_after_run = true;

        ProcessPoolManager pool(policy);
        const auto key = make_key();
        const auto spec = make_spec(root.path);
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            auto result = lease.value().run(run_request("bad-json", {{"mode", "bad_json"}}));
            REQUIRE_FALSE(result.ok());
            REQUIRE(result.status.code() == ErrorCode::kJsonSyntax);
            REQUIRE(result.worker_destroyed);
        }
        REQUIRE(pool.stats().protocol_failures == 1);
    }

    SECTION("oversized worker message kills the worker") {
        TempRoot root;
        ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = 250ms;
        policy.reset_after_run = true;

        ProcessPoolManager pool(policy);
        auto spec = make_spec(root.path);
        spec.max_message_bytes = 256;
        const auto key = make_key();
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            auto result = lease.value().run(
                run_request("large", {{"mode", "large_output"}, {"bytes", 2048}}));
            REQUIRE_FALSE(result.ok());
            REQUIRE(result.status.code() == ErrorCode::kResourceExhausted);
            REQUIRE(result.worker_destroyed);
        }
    }

    SECTION("reset failure prevents pooling") {
        TempRoot root;
        ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = 250ms;
        policy.reset_after_run = true;

        ProcessPoolManager pool(policy);
        const auto key = make_key();
        const auto spec = make_spec(root.path);
        std::string first_worker;
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            auto result =
                lease.value().run(run_request("reset-failure", {{"mode", "reset_failure"}}));
            REQUIRE(result.ok());
            first_worker = result.worker_id;
        }
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            REQUIRE_FALSE(lease.value().reused());
            auto result = lease.value().run(run_request("after-reset", {{"lhs", 5}, {"rhs", 5}}));
            REQUIRE(result.ok());
            REQUIRE(result.worker_id != first_worker);
        }
    }

    SECTION("health failure prevents pooling") {
        TempRoot root;
        ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = 250ms;
        policy.reset_after_run = true;

        ProcessPoolManager pool(policy);
        const auto key = make_key();
        const auto spec = make_spec(root.path);
        std::string first_worker;
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            auto result =
                lease.value().run(run_request("health-failure", {{"mode", "health_failure"}}));
            REQUIRE(result.ok());
            first_worker = result.worker_id;
        }
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            REQUIRE_FALSE(lease.value().reused());
            auto result = lease.value().run(run_request("after-health", {{"lhs", 8}, {"rhs", 9}}));
            REQUIRE(result.ok());
            REQUIRE(result.worker_id != first_worker);
        }
    }
}

TEST_CASE("Wrong worker field types cannot escape cleanup or leak reservations",
          "[unit][process][defensive]") {
    require_worker_available();
    TempRoot root;
    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = 500ms;
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    ProcessPoolManager pool(policy, budget);
    const auto key = make_key();
    const auto spec = make_spec(root.path);
    std::string fault;
    SECTION("run response") { fault = "run"; }
    SECTION("reset in lease destructor") { fault = "reset"; }
    SECTION("health in lease destructor") { fault = "health"; }
    SECTION("shutdown protocol") { fault = "shutdown"; }
    {
        auto lease = pool.acquire(key, spec);
        REQUIRE(lease.ok());
        const auto result = lease.value().run(run_request(
            "wrong-types", {{"mode", fault == "run" ? "wrong_field_type" : "malformed_control"},
                            {"fault_kind", fault}}));
        if (fault == "run") {
            REQUIRE_FALSE(result.ok());
            CHECK(result.status.code() == ErrorCode::kTypeMismatch);
            CHECK(result.worker_destroyed);
        } else {
            REQUIRE(result.ok());
        }
    }
    if (fault == "shutdown") pool.shutdown();
    const auto stats = pool.stats();
    CHECK(stats.active_leases == 0);
    CHECK(stats.active_workers == 0);
    CHECK(stats.idle_workers == 0);
    CHECK(stats.workers_destroyed == 1);
    CHECK(budget->stats().active_workers == 0);
    if (fault != "shutdown") {
        auto next = pool.acquire(key, spec);
        REQUIRE(next.ok());
        CHECK_FALSE(next.value().reused());
        CHECK(next.value().run(run_request("healthy", {{"lhs", 1}, {"rhs", 2}})).ok());
    }
}

TEST_CASE("Process pool shutdown clears idle workers", "[unit][process]") {
    require_worker_available();
    TempRoot root;
    ProcessPoolPolicy policy;
    policy.max_workers = 1;
    policy.lease_timeout = 250ms;
    policy.reset_after_run = true;

    ProcessPoolManager pool(policy);
    const auto key = make_key();
    const auto spec = make_spec(root.path);

    {
        auto lease = pool.acquire(key, spec);
        REQUIRE(lease.ok());
        REQUIRE(pool.stats().active_leases == 1);
        auto result = lease.value().run(run_request("before-shutdown", {{"lhs", 10}, {"rhs", 20}}));
        REQUIRE(result.ok());
    }

    REQUIRE(pool.stats().active_leases == 0);
    REQUIRE(pool.stats().idle_workers == 1);
    pool.shutdown();
    const auto stats = pool.stats();
    REQUIRE(stats.idle_workers == 0);
    REQUIRE(stats.active_workers == 0);
    REQUIRE(stats.workers_destroyed >= 1);

    auto after_shutdown = pool.acquire(key, spec);
    REQUIRE(after_shutdown.is_error());
    REQUIRE(after_shutdown.status().code() == ErrorCode::kCancelled);
}

TEST_CASE("PBE02 process fault matrix returns to a healthy quiescent pool",
          "[unit][process][reliability][defensive]") {
    require_worker_available();

    const auto run_v1_fault = [](const nlohmann::json& fault_payload, ErrorCode expected_code,
                                 std::size_t stderr_limit = 8U * 1024U) {
        TempRoot root;
        ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = 250ms;
        policy.reset_after_run = true;
        ProcessPoolManager pool(policy);
        auto spec = make_spec(root.path);
        spec.max_stderr_bytes = stderr_limit;
        const auto key = make_key();
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            auto failed = lease.value().run(run_request("fault", fault_payload));
            REQUIRE_FALSE(failed.ok());
            CHECK(failed.status.code() == expected_code);
            CHECK(failed.worker_destroyed);
        }
        CHECK(pool.stats().active_leases == 0);
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            CHECK_FALSE(lease.value().reused());
            auto healthy = lease.value().run(run_request("healthy", {{"lhs", 20}, {"rhs", 22}}));
            REQUIRE(healthy.ok());
            CHECK(nlohmann::json::parse(healthy.payload_json).at("result") == 42);
        }
        pool.shutdown();
        CHECK(pool.stats().active_leases == 0);
        CHECK(pool.stats().active_workers == 0);
    };

    SECTION("abrupt worker exit") {
        run_v1_fault({{"mode", "abrupt_exit"}}, ErrorCode::kRuntimeError);
    }
    SECTION("stderr overflow") {
        run_v1_fault({{"mode", "stderr_overflow"}, {"bytes", 4096}}, ErrorCode::kResourceExhausted,
                     128);
    }

    const auto run_v2_fault = [](const nlohmann::json& fault_payload, ErrorCode expected_code,
                                 std::size_t budget_bytes) {
        TempRoot root;
        SharedArtifactBudget budget;
        budget.max_total_bytes = budget_bytes;
        budget.max_run_bytes = budget_bytes;
        budget.max_node_bytes = budget_bytes;
        SharedArtifactStore store(budget, 31);
        ProcessPoolPolicy policy;
        policy.max_workers = 1;
        policy.lease_timeout = 250ms;
        policy.reset_after_run = true;
        ProcessPoolManager pool(policy);
        auto spec = make_v2_spec(root.path, store);
        const auto key = make_v2_key(31);
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            auto failed = lease.value().run(run_request("artifact-fault", fault_payload));
            REQUIRE_FALSE(failed.ok());
            CHECK(failed.status.code() == expected_code);
            CHECK(failed.worker_destroyed);
        }
        CHECK(pool.stats().active_leases == 0);
        CHECK(store.stats().active_allocations == 0);
        {
            auto lease = pool.acquire(key, spec);
            REQUIRE(lease.ok());
            CHECK_FALSE(lease.value().reused());
            auto healthy = lease.value().run(
                run_request("healthy-after-artifact", {{"lhs", 19}, {"rhs", 23}}));
            REQUIRE(healthy.ok());
            CHECK(nlohmann::json::parse(healthy.payload_json).at("result") == 42);
        }
        pool.shutdown();
        store.shutdown();
        CHECK(pool.stats().active_leases == 0);
        CHECK(store.stats().active_allocations == 0);
    };

    SECTION("incomplete artifact commit") {
        run_v2_fault({{"mode", "incomplete_artifact_commit"}, {"text", "abc"}},
                     ErrorCode::kMissingDependency, 1024);
    }
    SECTION("artifact byte count mismatch") {
        run_v2_fault({{"mode", "shared_artifact_bytes_mismatch"}, {"text", "abc"}},
                     ErrorCode::kInvalidArgument, 1024);
    }
    SECTION("artifact digest mismatch") {
        run_v2_fault({{"mode", "shared_artifact_digest_mismatch"}, {"text", "abc"}},
                     ErrorCode::kInvalidArgument, 1024);
    }
    SECTION("legacy shared layout is rejected before allocation") {
        run_v2_fault({{"mode", "shared_artifact"},
                      {"text", "abc"},
                      {"shared_layout", "openocean.shared.v1"}},
                     ErrorCode::kPluginVersionMismatch, 1024);
    }
    SECTION("missing shared layout is rejected before allocation") {
        run_v2_fault({{"mode", "shared_artifact"}, {"text", "abc"}, {"shared_layout", ""}},
                     ErrorCode::kPluginVersionMismatch, 1024);
    }
    SECTION("artifact allocation budget exhaustion") {
        run_v2_fault({{"mode", "shared_artifact"}, {"text", std::string(64, 'x')}},
                     ErrorCode::kResourceExhausted, 16);
    }
}

TEST_CASE("Process pool destroys descendants on timeout and malformed protocol",
          "[unit][process][process-tree]") {
    require_worker_available();
    TempRoot root;
    for (const auto* mode : {"tree_timeout", "tree_bad_json"}) {
        ProcessPoolManager pool;
        auto lease = pool.acquire(make_key(), make_spec(root.path));
        REQUIRE(lease.ok());
        const auto marker = root.path / mode;
        auto request = run_request(mode, {{"mode", mode}, {"marker", marker.string()}});
        request.timeout = 500ms;
        const auto started = std::chrono::steady_clock::now();
        const auto result = lease.value().run(request);
        CHECK_FALSE(result.ok());
        CHECK(result.worker_destroyed);
        CHECK(std::chrono::steady_clock::now() - started < 3s);
        REQUIRE(std::filesystem::exists(marker.string() + ".started"));
        std::this_thread::sleep_for(1700ms);
        CHECK_FALSE(std::filesystem::exists(marker));
    }
}

TEST_CASE("Shared worker budget counts idle workers across run managers",
          "[unit][process][worker-budget]") {
    require_worker_available();
    TempRoot first_root, second_root;
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    ProcessPoolPolicy policy;
    policy.max_workers = 4;
    policy.lease_timeout = 2s;
    ProcessPoolManager first(policy, budget), second(policy, budget);
    auto first_lease = first.acquire(make_key(), make_spec(first_root.path));
    REQUIRE(first_lease.ok());
    CHECK(budget->stats().active_workers == 1);
    concurrency::CancellationTokenSource cancelled;
    auto waiting = std::async(std::launch::async, [&] {
        return second.acquire(make_key(8), make_spec(second_root.path), cancelled.token());
    });
    CHECK(waiting.wait_for(100ms) == std::future_status::timeout);
    cancelled.cancel();
    auto cancelled_lease = waiting.get();
    REQUIRE(cancelled_lease.is_error());
    CHECK(cancelled_lease.status().code() == ErrorCode::kCancelled);
    CHECK(budget->stats().active_workers == 1);
    first_lease.value() = WorkerLease{};
    CHECK(budget->stats().active_workers == 1);  // idle still consumes capacity
    {
        auto lease = second.acquire(make_key(8), make_spec(second_root.path));
        REQUIRE(lease.ok());
        CHECK(budget->stats().peak_workers == 1);
        CHECK(first.stats().idle_workers == 0);  // another run can reclaim idle capacity
        CHECK(first.stats().workers_destroyed == 1);
    }
    first.shutdown();
    second.shutdown();
    CHECK(budget->stats().active_workers == 0);
    CHECK(budget->stats().cleanup_failures == 0);
}

TEST_CASE("Pool cancellation destroys the active worker tree and releases its budget",
          "[unit][process][process-tree][worker-budget]") {
    require_worker_available();
    TempRoot root;
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    ProcessPoolManager pool({}, budget);
    auto lease = pool.acquire(make_key(), make_spec(root.path));
    REQUIRE(lease.ok());
    const auto marker = root.path / "cancelled-child";
    auto request = run_request("cancel", {{"mode", "tree_timeout"}, {"marker", marker.string()}});
    request.timeout = 10s;
    concurrency::CancellationTokenSource cancelled;
    request.cancellation = cancelled.token();
    std::jthread trigger([&] {
        std::this_thread::sleep_for(250ms);
        cancelled.cancel();
    });
    const auto started = std::chrono::steady_clock::now();
    const auto result = lease.value().run(request);
    CHECK(result.status.code() == ErrorCode::kCancelled);
    CHECK(result.worker_destroyed);
    CHECK(std::chrono::steady_clock::now() - started < 3s);
    CHECK(budget->stats().active_workers == 0);
    REQUIRE(std::filesystem::exists(marker.string() + ".started"));
    std::this_thread::sleep_for(1700ms);
    CHECK_FALSE(std::filesystem::exists(marker));
}

TEST_CASE("Pool shutdown interrupts a shared budget waiter",
          "[unit][process][worker-budget][shutdown]") {
    require_worker_available();
    TempRoot root;
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    auto held = budget->acquire(budget.get(), std::chrono::steady_clock::now() + 1s);
    REQUIRE(held.ok());
    ProcessPoolPolicy policy;
    policy.lease_timeout = 10s;
    ProcessPoolManager pool(policy, budget);
    auto waiting = std::async(std::launch::async,
                              [&] { return pool.acquire(make_key(), make_spec(root.path)); });
    CHECK(waiting.wait_for(100ms) == std::future_status::timeout);
    pool.shutdown();
    REQUIRE(waiting.wait_for(1s) == std::future_status::ready);
    CHECK(waiting.get().status().code() == ErrorCode::kCancelled);
    CHECK(pool.stats().workers_started == 0);
    CHECK(budget->stats().active_workers == 1);  // another owner's reservation is retained
}

TEST_CASE("Pool shutdown cancels an active request without a caller token",
          "[unit][process][worker-budget][shutdown]") {
    require_worker_available();
    TempRoot root;
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    ProcessPoolManager pool({}, budget);
    auto lease = pool.acquire(make_key(), make_spec(root.path));
    REQUIRE(lease.ok());
    const auto marker = root.path / "shutdown-child";
    auto request = run_request("shutdown", {{"mode", "tree_timeout"}, {"marker", marker.string()}});
    request.timeout = 10s;
    auto running = std::async(std::launch::async, [&] { return lease.value().run(request); });
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!std::filesystem::exists(marker.string() + ".started") &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(10ms);
    REQUIRE(std::filesystem::exists(marker.string() + ".started"));
    pool.shutdown();
    REQUIRE(running.wait_for(1s) == std::future_status::ready);
    CHECK(running.get().status.code() == ErrorCode::kCancelled);
    CHECK(budget->stats().active_workers == 0);
    std::this_thread::sleep_for(1700ms);
    CHECK_FALSE(std::filesystem::exists(marker));
}

TEST_CASE("One-shot transport refuses cancelled and expired launches before taking a worker slot",
          "[unit][process][oneshot][worker-budget]") {
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    OneShotProcessSpec spec;
    spec.executable = "a-program-that-must-never-launch";
    spec.deadline = std::chrono::steady_clock::now() + 1s;
    concurrency::CancellationTokenSource cancelled;
    cancelled.cancel();
    const auto cancelled_result =
        run_one_shot_process(spec, "request\n", cancelled.token(), budget);
    CHECK(cancelled_result.status.code() == ErrorCode::kCancelled);
    CHECK(budget->stats().peak_workers == 0);
    spec.deadline = std::chrono::steady_clock::now() - 1ms;
    const auto expired_result = run_one_shot_process(spec, "request\n", {}, budget);
    CHECK(expired_result.status.code() == ErrorCode::kTimeout);
    CHECK(budget->stats().peak_workers == 0);
}

TEST_CASE("An abandoned budget waiter cannot block the next owner's admission",
          "[unit][process][worker-budget]") {
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    int first_owner = 1;
    int cancelled_owner = 2;
    int next_owner = 3;
    auto held = budget->acquire(&first_owner, std::chrono::steady_clock::now() + 1s);
    REQUIRE(held.ok());
    concurrency::CancellationTokenSource cancelled;
    auto waiting = std::async(std::launch::async, [&] {
        return budget->acquire(&cancelled_owner, std::chrono::steady_clock::now() + 2s,
                               cancelled.token());
    });
    CHECK(waiting.wait_for(50ms) == std::future_status::timeout);
    cancelled.cancel();
    REQUIRE(waiting.wait_for(1s) == std::future_status::ready);
    CHECK(waiting.get().status().code() == ErrorCode::kCancelled);
    held.value() = ProcessWorkerPermit{};
    auto admitted = budget->acquire(&next_owner, std::chrono::steady_clock::now() + 500ms);
    REQUIRE(admitted.ok());
    CHECK(budget->stats().active_workers == 1);
    admitted.value() = ProcessWorkerPermit{};
    CHECK(budget->stats().active_workers == 0);
}

TEST_CASE("One pool reclaims its own idle generation through the shared budget",
          "[unit][process][worker-budget][generation]") {
    require_worker_available();
    TempRoot root;
    auto budget = std::make_shared<ProcessWorkerBudget>(1);
    ProcessPoolManager pool({}, budget);
    auto first = pool.acquire(make_key(1), make_spec(root.path));
    REQUIRE(first.ok());
    const auto first_worker = first.value().worker_id();
    first.value() = WorkerLease{};
    REQUIRE(pool.stats().idle_workers == 1);
    auto second = pool.acquire(make_key(2), make_spec(root.path));
    REQUIRE(second.ok());
    CHECK(second.value().worker_id() != first_worker);
    CHECK(budget->stats().peak_workers == 1);
    CHECK(pool.stats().workers_destroyed == 1);
    second.value() = WorkerLease{};
    pool.shutdown();
    CHECK(budget->stats().active_workers == 0);
    CHECK(budget->stats().cleanup_failures == 0);
}

TEST_CASE("Pool key ordering compares identity fields without delimiter collisions",
          "[unit][process][identity]") {
    auto left = make_key();
    auto right = make_key();
    left.plugin_id = "model|provider";
    left.plugin_version = "1";
    right.plugin_id = "model";
    right.plugin_version = "provider|1";
    REQUIRE(left.to_string() == right.to_string());
    CHECK_FALSE(left == right);
    CHECK((left < right || right < left));
    std::map<ProcessPoolKey, int> identities;
    identities.emplace(left, 1);
    identities.emplace(right, 2);
    CHECK(identities.size() == 2);
}

TEST_CASE("Persistent worker arguments preserve spaces quotes and Windows path separators",
          "[unit][process][platform][arguments]") {
    require_worker_available();
    TempRoot root;
    auto spec = make_spec(root.path);
    spec.arguments = {"",
                      "two words",
                      "C:\\plain\\path",
                      "C:\\path with spaces\\",
                      "quote\"inside",
                      "slashes\\\\\"quote"};
    ProcessPoolManager pool;
    auto lease = pool.acquire(make_key(), spec);
    REQUIRE(lease.ok());
    auto response = lease.value().run(run_request("arguments", {{"mode", "echo_arguments"}}));
    REQUIRE(response.ok());
    const auto payload = nlohmann::json::parse(response.payload_json);
    CHECK(payload.at("arguments").get<std::vector<std::string>>() == spec.arguments);
}

TEST_CASE("Process worker identities cannot collide through separators", "[process][structured]") {
    openocean::process::ProcessPoolKey left;
    left.plugin_id = "ocean";
    left.plugin_version = "1.0.0";
    left.cache_identity = "a|b";
    left.executable_digest = "c";
    auto right = left;
    right.cache_identity = "a";
    right.executable_digest = "b|c";
    auto a = left.semantic_digest();
    auto b = right.semantic_digest();
    REQUIRE(a.ok());
    REQUIRE(b.ok());
    REQUIRE(a.value() != b.value());
    right = left;
    ++right.generation;
    REQUIRE(a.value() != right.semantic_digest().value());
}

TEST_CASE("Process requests own structured payloads and reject ambiguous legacy DTOs",
          "[process][structured]") {
    require_worker_available();
    TempRoot root;
    ProcessPoolManager pool;
    auto lease = pool.acquire(make_key(), make_spec(root.path));
    REQUIRE(lease.ok());
    auto request = run_request("structured", {{"lhs", 2}, {"rhs", 3}});
    request.payload_json.clear();
    nlohmann::json authored = {{"lhs", 2}, {"rhs", 3}};
    request.payload = authored;
    authored["lhs"] = 90;
    auto result = lease.value().run(request);
    REQUIRE(result.ok());
    REQUIRE(result.payload.has_value());
    REQUIRE(result.payload_json.empty());
    request.request_id = "ambiguous";
    request.payload_json = "{}";
    auto rejected = lease.value().run(request);
    REQUIRE_FALSE(rejected.ok());
    REQUIRE(rejected.status.code() == ErrorCode::kInvalidArgument);
}
