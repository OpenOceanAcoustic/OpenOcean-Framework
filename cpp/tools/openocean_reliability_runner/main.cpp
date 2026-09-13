#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>
#include <vector>

#include "openocean/artifact/shared_artifact_store.hpp"
#include "openocean/concurrency/thread_pool.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/process/process_pool.hpp"
#include "openocean/provenance/provenance_writer.hpp"
#include "openocean/resource/resource_ledger.hpp"
#include "openocean/trace/trace_recorder.hpp"
#include "openocean/version.hpp"

#ifndef OO_GIT_COMMIT
#define OO_GIT_COMMIT "unknown"
#endif

namespace {

namespace fs = std::filesystem;
using Json = nlohmann::ordered_json;
using namespace std::chrono_literals;

struct Options {
    std::string profile;
    fs::path worker;
    fs::path output;
    std::uint64_t seed = 1;
    std::uint64_t duration_ms = 0;
    bool test_override = false;
};

std::uint64_t profile_duration_ms(std::string_view profile) {
    if (profile == "smoke") return std::size_t{60U} * 1000U;
    if (profile == "nightly") return std::size_t{60U} * 60U * 1000U;
    if (profile == "release") return std::size_t{8U} * 60U * 60U * 1000U;
    return 0;
}

bool parse_options(int argc, char** argv, Options& options) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const auto value = [&](std::string& out) {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        std::string text;
        if (arg == "--profile" && value(text))
            options.profile = text;
        else if (arg == "--worker" && value(text))
            options.worker = text;
        else if (arg == "--output" && value(text))
            options.output = text;
        else if (arg == "--seed" && value(text))
            options.seed = std::stoull(text);
        else if (arg == "--duration-ms" && value(text))
            options.duration_ms = std::stoull(text);
        else if (arg == "--test-override")
            options.test_override = true;
        else
            return false;
    }
    const auto required_duration = profile_duration_ms(options.profile);
    if (required_duration == 0 || options.worker.empty() || options.output.empty()) return false;
    if (!options.test_override && options.duration_ms != 0 &&
        options.duration_ms != required_duration) {
        return false;
    }
    if (!options.test_override) options.duration_ms = required_duration;
    return options.duration_ms > 0;
}

openocean::process::ProcessPoolKey pool_key() {
    openocean::process::ProcessPoolKey key;
    key.plugin_id = "openocean.reliability.mock";
    key.plugin_version = "1.0.0";
    key.abi_version = "openocean.process.abi.v1";
    key.manifest_node_id = "Reliability.Mock";
    key.cache_identity = "pbe02.reliability.v1";
    key.executable_digest = "test-worker";
    key.environment_fingerprint = "env:empty";
    key.generation = 1;
    return key;
}

openocean::process::ProcessWorkerSpec worker_spec(const Options& options,
                                                  const fs::path& pool_root) {
    openocean::process::ProcessWorkerSpec spec;
    spec.executable = options.worker;
    spec.pool_root = pool_root;
    spec.protocol_version = openocean::process::kProcessWorkerProtocol;
    spec.cache_identity = "pbe02.reliability.v1";
    spec.executable_digest = "test-worker";
    spec.environment_fingerprint = "env:empty";
    spec.init_timeout = 2s;
    spec.run_timeout = 2s;
    spec.control_timeout = 2s;
    spec.max_stdout_bytes = std::size_t{32U} * 1024U;
    spec.max_stderr_bytes = 256;
    spec.max_message_bytes = std::size_t{32U} * 1024U;
    return spec;
}

openocean::process::ProcessRunRequest request(std::string id, const Json& payload) {
    openocean::process::ProcessRunRequest request;
    request.request_id = std::move(id);
    request.run_id = "reliability-run";
    request.node_id = "Reliability.Mock";
    request.payload_json = payload.dump();
    request.timeout = 2s;
    return request;
}

std::string digest_file(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    openocean::hashing::HashBuilder hash;
    std::array<char, std::size_t{64U} * 1024U> buffer{};
    while (stream) {
        stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        if (stream.gcount() > 0) {
            hash.update(buffer.data(), static_cast<std::size_t>(stream.gcount()));
        }
    }
    return hash.finalize().to_hex();
}

Json observation_json(const openocean::resource::ResourceObservation& value) {
    return Json{
        {"active_runs", value.active_runs},
        {"queued_thread_tasks", value.queued_thread_tasks},
        {"active_thread_tasks", value.active_thread_tasks},
        {"active_process_workers", value.active_process_workers},
        {"idle_process_workers", value.idle_process_workers},
        {"active_worker_leases", value.active_worker_leases},
        {"shared_allocations", value.shared_allocations},
        {"shared_bytes", value.shared_bytes},
        {"managed_temp_directories", value.managed_temp_directories},
        {"quiescent", value.quiescent()},
    };
}

openocean::resource::ResourceObservation observe(
    std::size_t active_runs, const openocean::concurrency::ThreadPool& threads,
    const openocean::process::ProcessPoolManager& processes) {
    openocean::resource::ResourceObservation value;
    value.active_runs = active_runs;
    const auto thread_stats = threads.stats();
    value.queued_thread_tasks =
        thread_stats.global_queue_size + thread_stats.total_local_queue_size;
    value.active_thread_tasks = thread_stats.active_cpu_workers + thread_stats.active_io_workers;
    const auto process_stats = processes.stats();
    value.active_process_workers = process_stats.active_workers;
    value.idle_process_workers = process_stats.idle_workers;
    value.active_worker_leases = process_stats.active_leases;
    return value;
}

bool write_json_atomic(const fs::path& path, const Json& value) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return false;
    const auto temporary = path.string() + ".tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) return false;
        stream << value.dump(2) << '\n';
        if (!stream.good()) return false;
    }
    fs::rename(temporary, path, ec);
    if (ec) fs::remove(temporary, ec);
    return !ec;
}

}  // namespace

int main(int argc, char** argv) try {
    if (argc == 2 && argv != nullptr && argv[1] != nullptr &&
        std::string_view(argv[1]) == "--version") {
        std::cout << openocean::product_version_banner("openocean_reliability_runner") << '\n';
        return 0;
    }
    Options options;
    try {
        if (!parse_options(argc, argv, options) || !fs::is_regular_file(options.worker)) {
            std::cerr << "usage: openocean_reliability_runner --profile smoke|nightly|release "
                         "--worker <path> --output <report.json> [--seed N] "
                         "[--test-override --duration-ms N]\n";
            return 2;
        }
    } catch (...) {
        return 2;
    }

    const auto evidence_root =
        options.output.parent_path() / (options.output.stem().string() + ".evidence");
    std::error_code ec;
    fs::remove_all(evidence_root, ec);
    fs::create_directories(evidence_root, ec);
    if (ec) return 3;

    openocean::concurrency::ThreadPoolOptions thread_options;
    thread_options.num_workers = 4;
    thread_options.num_io_workers = 0;
    thread_options.enable_detailed_stats = true;
    openocean::concurrency::ThreadPool threads(thread_options);
    openocean::process::ProcessPoolPolicy pool_policy;
    pool_policy.max_workers = 8;
    pool_policy.lease_timeout = 2s;
    pool_policy.idle_ttl = 5s;
    pool_policy.max_requests_per_worker = 32;
    pool_policy.reset_after_run = true;
    openocean::process::ProcessPoolManager processes(pool_policy);
    const auto key = pool_key();
    const auto spec = worker_spec(options, evidence_root / "workers");
    openocean::resource::ResourceLedger ledger;

    openocean::trace::TraceSessionConfig trace_config;
    trace_config.output_path = evidence_root / "reliability.ootrace";
    openocean::trace::TraceRecorder trace(trace_config);

    std::atomic<std::uint64_t> request_sequence{0};
    std::uint64_t iterations = 0;
    std::uint64_t injected = 0;
    std::uint64_t expected_failures = 0;
    std::uint64_t unexpected = 0;
    const std::vector<Json> faults{
        Json{{"mode", "bad_json"}},
        Json{{"mode", "mismatch"}},
        Json{{"mode", "abrupt_exit"}},
        Json{{"mode", "stderr_overflow"}, {"bytes", 4096}},
    };
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = started + std::chrono::milliseconds(options.duration_ms);

    while (std::chrono::steady_clock::now() < deadline) {
        std::vector<std::future<std::array<std::uint64_t, 3>>> futures;
        futures.reserve(4);
        (void)ledger.record("batch.running", observe(4, threads, processes));
        for (std::size_t task_index = 0; task_index < 4; ++task_index) {
            const auto& fault = faults[(iterations + task_index + options.seed) % faults.size()];
            futures.push_back(threads.submit(
                openocean::concurrency::TaskPriority::kNormal,
                [&, fault]() -> std::array<std::uint64_t, 3> {
                    std::array<std::uint64_t, 3> counts{1, 0, 0};
                    auto lease = processes.acquire(key, spec);
                    if (lease.is_error()) {
                        counts[2] = 1;
                        return counts;
                    }
                    const auto id = request_sequence.fetch_add(1);
                    auto failed = lease.value().run(request("fault-" + std::to_string(id), fault));
                    if (!failed.ok())
                        counts[1] = 1;
                    else
                        counts[2] = 1;
                    lease.value().invalidate();

                    auto healthy_lease = processes.acquire(key, spec);
                    if (healthy_lease.is_error()) {
                        ++counts[2];
                        return counts;
                    }
                    const auto healthy_id = request_sequence.fetch_add(1);
                    auto healthy = healthy_lease.value().run(request(
                        "healthy-" + std::to_string(healthy_id), Json{{"lhs", 20}, {"rhs", 22}}));
                    if (!healthy.ok()) ++counts[2];
                    return counts;
                }));
        }
        bool batch_running = true;
        while (batch_running) {
            batch_running = false;
            for (auto& future : futures) {
                if (future.wait_for(0ms) != std::future_status::ready) {
                    batch_running = true;
                    break;
                }
            }
            if (batch_running) {
                (void)ledger.record("batch.observed", observe(4, threads, processes));
                std::this_thread::sleep_for(1ms);
            }
        }
        for (auto& future : futures) {
            if (!future.valid()) {
                ++unexpected;
                continue;
            }
            const auto counts = future.get();
            injected += counts[0];
            expected_failures += counts[1];
            unexpected += counts[2];
        }
        ++iterations;
        (void)ledger.record("batch.finished", observe(0, threads, processes));
        openocean::trace::TraceEvent event;
        event.channel = openocean::trace::TraceChannel::kProcess;
        event.importance = openocean::trace::TraceImportance::kAuditCritical;
        event.name = "reliability.batch.completed";
        event.run_id = "pbe02-" + options.profile;
        event.attributes = {
            {"iteration", std::to_string(iterations)},
            {"unexpected", std::to_string(unexpected)},
        };
        if (!trace.record(std::move(event)).ok()) ++unexpected;
    }

    threads.shutdown(5s);
    processes.shutdown();
    (void)ledger.record("runner.quiescent", observe(0, threads, processes));
    const auto resources = ledger.summary();
    const auto quiescence = ledger.verify_quiescent();
    auto trace_summary = trace.finish();
    if (trace_summary.is_error()) ++unexpected;

    openocean::provenance::RunSnapshot snapshot;
    snapshot.metadata.run_id = "pbe02-" + options.profile;
    snapshot.metadata.graph_id = "pbe02.reliability";
    snapshot.metadata.plan_id = "pbe02.reliability.v1";
    snapshot.metadata.workflow_name = "PBE-02 Reliability " + options.profile;
    snapshot.metadata.outcome = unexpected == 0 && quiescence.ok()
                                    ? openocean::provenance::RunOutcome::kSucceeded
                                    : openocean::provenance::RunOutcome::kFailed;
    snapshot.metadata.started_unix_millis = 1;
    snapshot.metadata.finished_unix_millis = 2;
    snapshot.attributes = {
        {"profile", options.profile},
        {"iterations", std::to_string(iterations)},
        {"faults.injected", std::to_string(injected)},
        {"faults.expected", std::to_string(expected_failures)},
        {"faults.unexpected", std::to_string(unexpected)},
        {"resource.final.quiescent", quiescence.ok() ? "true" : "false"},
    };
    const auto snapshot_path = evidence_root / "snapshot.json";
    const auto snapshot_status =
        openocean::provenance::ProvenanceWriter{}.write_json(snapshot, snapshot_path);
    if (!snapshot_status.ok()) ++unexpected;

    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - started);
    const bool certified =
        !options.test_override &&
        elapsed.count() >= static_cast<std::int64_t>(profile_duration_ms(options.profile)) &&
        unexpected == 0 && quiescence.ok() && trace_summary.ok() && snapshot_status.ok();
    Json report{
        {"format", "openocean.reliability_report"},
        {"format_version", 1},
        {"commit", OO_GIT_COMMIT},
        {"seed", options.seed},
        {"profile", options.profile},
        {"duration_ms", static_cast<std::uint64_t>(elapsed.count())},
        {"iterations", iterations},
        {"certified", certified},
        {"test_override", options.test_override},
        {"faults",
         Json{
             {"injected", injected},
             {"expected", expected_failures},
             {"unexpected", unexpected},
         }},
        {"peak_resources", observation_json(resources.peak)},
        {"final_resources", observation_json(resources.current.observation)},
        {"trace",
         Json{
             {"path", trace_config.output_path.generic_string()},
             {"digest", trace_summary.ok() ? trace_summary.value().payload_digest : ""},
         }},
        {"snapshot",
         Json{
             {"path", snapshot_path.generic_string()},
             {"digest", snapshot_status.ok() ? digest_file(snapshot_path) : ""},
         }},
    };
    if (!write_json_atomic(options.output, report)) return 4;
    std::cout << report.dump() << '\n';
    return unexpected == 0 && quiescence.ok() ? 0 : 5;
} catch (const std::exception& error) {
    std::cerr << "OpenOcean command failed: " << error.what() << '\n';
    return 1;
} catch (...) {
    std::cerr << "OpenOcean command failed with an unknown exception\n";
    return 1;
}
