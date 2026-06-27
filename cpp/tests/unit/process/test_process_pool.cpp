#include "openocean/process/process_pool.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

using namespace openocean;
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

ProcessRunRequest run_request(std::string id, nlohmann::json payload) {
    ProcessRunRequest request;
    request.request_id = std::move(id);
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
    REQUIRE(validate_process_pool_key(key).ok());

    key.plugin_id.clear();
    REQUIRE(validate_process_pool_key(key).code() == ErrorCode::kInvalidArgument);

    auto spec = make_spec(root.path);
    REQUIRE(validate_process_worker_spec(spec).ok());

    spec.executable.clear();
    REQUIRE(validate_process_worker_spec(spec).code() == ErrorCode::kInvalidArgument);

    ProcessPoolPolicy policy;
    REQUIRE(validate_process_pool_policy(policy).ok());
    policy.max_workers = 0;
    REQUIRE(validate_process_pool_policy(policy).code() == ErrorCode::kInvalidArgument);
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

    auto first = pool.acquire(key, spec);
    REQUIRE(first.ok());

    auto second = pool.acquire(key, spec);
    REQUIRE(second.is_error());
    REQUIRE(second.status().code() == ErrorCode::kTimeout);
    REQUIRE(pool.stats().leases_timed_out == 1);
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
            auto result = lease.value().run(
                run_request("reset-failure", {{"mode", "reset_failure"}}));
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
            auto result = lease.value().run(
                run_request("health-failure", {{"mode", "health_failure"}}));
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
        auto result = lease.value().run(run_request("before-shutdown", {{"lhs", 10}, {"rhs", 20}}));
        REQUIRE(result.ok());
    }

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
