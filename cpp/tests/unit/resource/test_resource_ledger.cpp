#include "openocean/resource/resource_ledger.hpp"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

namespace resource = openocean::resource;

TEST_CASE("ResourceLedger records bounded current and peak facts",
          "[unit][resource][reliability]") {
    resource::ResourceLedgerConfig config;
    config.max_samples = 2;
    resource::ResourceLedger ledger(config);

    resource::ResourceObservation first;
    first.active_runs = 1;
    first.active_thread_tasks = 2;
    first.active_process_workers = 1;
    first.active_worker_leases = 1;
    first.shared_allocations = 3;
    first.shared_bytes = 4096;
    REQUIRE(ledger.record("run.started", first).ok());

    resource::ResourceObservation second;
    second.active_runs = 1;
    second.active_thread_tasks = 1;
    second.shared_allocations = 1;
    second.shared_bytes = 1024;
    REQUIRE(ledger.record("run.draining", second).ok());

    resource::ResourceObservation final;
    REQUIRE(ledger.record("engine.quiescent", final).ok());

    const auto summary = ledger.summary();
    REQUIRE(summary.samples.size() == 2);
    REQUIRE(summary.samples.front().label == "run.draining");
    REQUIRE(summary.samples.back().sequence == 3);
    REQUIRE(summary.dropped_samples == 1);
    REQUIRE(summary.current.observation.quiescent());
    REQUIRE(summary.peak.active_runs == 1);
    REQUIRE(summary.peak.active_thread_tasks == 2);
    REQUIRE(summary.peak.active_worker_leases == 1);
    REQUIRE(summary.peak.shared_allocations == 3);
    REQUIRE(summary.peak.shared_bytes == 4096);
    REQUIRE(ledger.verify_quiescent().ok());
}

TEST_CASE("ResourceLedger rejects invalid samples and reports leak fields",
          "[unit][resource][reliability][defensive]") {
    resource::ResourceLedgerConfig config;
    config.max_label_bytes = 8;
    resource::ResourceLedger ledger(config);

    REQUIRE_FALSE(ledger.record("", {}).ok());
    REQUIRE_FALSE(ledger.record(std::string("bad\0name", 8), {}).ok());
    REQUIRE_FALSE(ledger.record("too-long-label", {}).ok());

    resource::ResourceObservation leaked;
    leaked.active_runs = 1;
    leaked.active_worker_leases = 2;
    leaked.shared_allocations = 1;
    REQUIRE(ledger.record("leaked", leaked).ok());
    const auto status = ledger.verify_quiescent();
    REQUIRE_FALSE(status.ok());
    REQUIRE(status.code() == openocean::ErrorCode::kResourceExhausted);
    REQUIRE(status.message().find("active_runs=1") != std::string::npos);
    REQUIRE(status.message().find("active_worker_leases=2") != std::string::npos);
    REQUIRE(status.message().find("shared_allocations=1") != std::string::npos);
}

TEST_CASE("ResourceLedger JSON evidence round-trips deterministically",
          "[unit][resource][reliability][json]") {
    resource::ResourceLedger ledger;
    resource::ResourceObservation observation;
    observation.active_runs = 2;
    observation.queued_thread_tasks = 4;
    observation.idle_process_workers = 1;
    observation.managed_temp_directories = 3;
    REQUIRE(ledger.record("sample", observation).ok());

    const auto encoded = ledger.to_json();
    const auto json = nlohmann::json::parse(encoded);
    REQUIRE(json.at("format") == "openocean.resource_ledger");
    REQUIRE(json.at("format_version") == 1);
    REQUIRE(json.at("current").at("active_runs") == 2);
    REQUIRE(json.at("current").at("queued_thread_tasks") == 4);
    REQUIRE(json.at("current").at("idle_process_workers") == 1);
    REQUIRE(json.at("current").at("managed_temp_directories") == 3);
    REQUIRE(encoded == ledger.to_json());
}
