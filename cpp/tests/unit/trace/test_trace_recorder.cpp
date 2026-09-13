#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "../../../src/trace/trace_storage.hpp"
#include "openocean/hashing/hash_builder.hpp"
#include "openocean/trace/trace_recorder.hpp"

namespace trace = openocean::trace;

namespace {

std::filesystem::path unique_trace_path(std::string_view stem) {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    return std::filesystem::temp_directory_path() /
           (std::string(stem) + "-" + std::to_string(nonce) + ".ootrace");
}

trace::TraceEvent event(trace::TraceChannel channel, trace::TraceImportance importance,
                        std::string name) {
    trace::TraceEvent value;
    value.channel = channel;
    value.importance = importance;
    value.name = std::move(name);
    value.run_id = "run-001";
    value.node_id = "node-a";
    value.attributes.emplace("status", "succeeded");
    return value;
}

std::string read_bytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void write_bytes(const std::filesystem::path& path, std::string_view bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

void put_u32(std::string& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
        bytes[offset++] = static_cast<char>((value >> shift) & 0xffU);
    }
}

void put_u64(std::string& bytes, std::size_t offset, std::uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8) {
        bytes[offset++] = static_cast<char>((value >> shift) & 0xffU);
    }
}

void replace_body(std::string& bytes, std::string body) {
    constexpr std::size_t body_size_offset = 64;
    constexpr std::size_t digest_offset = 72;
    constexpr std::size_t body_offset = 136;
    openocean::hashing::HashBuilder builder;
    builder.update(body.data(), body.size());
    const auto digest = builder.finalize().to_hex();
    bytes.resize(body_offset);
    put_u64(bytes, body_size_offset, body.size());
    bytes.replace(digest_offset, digest.size(), digest);
    bytes.append(body);
}

std::string single_event_body(std::string encoded) {
    std::string body(4, '\0');
    put_u32(body, 0, static_cast<std::uint32_t>(encoded.size()));
    body.append(encoded);
    return body;
}

}  // namespace

TEST_CASE("TraceRecorder writes a versioned round-trip artifact", "[trace][unit]") {
    const auto path = unique_trace_path("openocean-trace-roundtrip");
    trace::TraceSessionConfig config;
    config.output_path = path;
    config.max_telemetry_events = 4;
    config.max_critical_events = 4;

    trace::TraceRecorder recorder(config);
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical,
                              "run.started"))
                .ok());
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kNode, trace::TraceImportance::kTelemetry,
                              "node.started"))
                .ok());

    auto finished = recorder.finish();
    REQUIRE(finished.ok());
    REQUIRE(finished.value().format_version == 1);
    REQUIRE(finished.value().event_count == 2);
    REQUIRE(finished.value().critical_event_count == 1);
    REQUIRE(finished.value().telemetry_event_count == 1);
    REQUIRE(finished.value().dropped_telemetry_events == 0);
    REQUIRE_FALSE(finished.value().payload_digest.empty());
    REQUIRE(std::filesystem::is_regular_file(path));

    auto loaded = trace::read_trace_artifact(path);
    REQUIRE(loaded.ok());
    REQUIRE(loaded.value().summary == finished.value());
    REQUIRE(loaded.value().events.size() == 2);
    REQUIRE(loaded.value().events[0].sequence == 1);
    REQUIRE(loaded.value().events[0].name == "run.started");
    REQUIRE(loaded.value().events[1].sequence == 2);
    REQUIRE(loaded.value().events[1].attributes.at("status") == "succeeded");

    std::filesystem::remove(path);
}

TEST_CASE("TraceRecorder filters channels and accounts for telemetry drops",
          "[trace][unit][defensive]") {
    const auto path = unique_trace_path("openocean-trace-filter");
    trace::TraceSessionConfig config;
    config.output_path = path;
    config.enabled_channels = trace::channel_mask(trace::TraceChannel::kRuntime) |
                              trace::channel_mask(trace::TraceChannel::kNode);
    config.max_telemetry_events = 1;
    config.max_critical_events = 1;

    trace::TraceRecorder recorder(config);
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kCache, trace::TraceImportance::kTelemetry,
                              "cache.filtered"))
                .ok());
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kNode, trace::TraceImportance::kTelemetry,
                              "node.kept"))
                .ok());
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kNode, trace::TraceImportance::kTelemetry,
                              "node.dropped"))
                .ok());
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical,
                              "run.kept"))
                .ok());

    const auto overflow =
        recorder.record(event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical,
                              "run.must-not-drop-silently"));
    REQUIRE_FALSE(overflow.ok());
    REQUIRE(overflow.code() == openocean::ErrorCode::kResourceExhausted);

    auto finished = recorder.finish();
    REQUIRE(finished.ok());
    REQUIRE(finished.value().event_count == 2);
    REQUIRE(finished.value().filtered_events == 1);
    REQUIRE(finished.value().dropped_telemetry_events == 1);
    REQUIRE(finished.value().rejected_critical_events == 1);

    std::filesystem::remove(path);
}

TEST_CASE("TraceRecorder disabled path is inert", "[trace][unit]") {
    trace::TraceSessionConfig config;
    config.enabled = false;
    trace::TraceRecorder recorder(config);

    REQUIRE_FALSE(recorder.enabled());
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical,
                              "ignored"))
                .ok());
    auto finished = recorder.finish();
    REQUIRE(finished.ok());
    REQUIRE(finished.value().event_count == 0);
    REQUIRE(finished.value().output_path.empty());
}

TEST_CASE("Trace artifact reader rejects truncation corruption and trailing bytes",
          "[trace][unit][defensive]") {
    const auto path = unique_trace_path("openocean-trace-corrupt");
    trace::TraceSessionConfig config;
    config.output_path = path;
    trace::TraceRecorder recorder(config);
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical,
                              "run.started"))
                .ok());
    REQUIRE(recorder.finish().ok());

    std::ifstream input(path, std::ios::binary);
    REQUIRE(input.good());
    std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    input.close();
    REQUIRE(bytes.size() > 16);

    const auto truncated_path = path.string() + ".truncated";
    {
        std::ofstream output(truncated_path, std::ios::binary);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size() - 1));
    }
    auto truncated = trace::read_trace_artifact(truncated_path);
    REQUIRE_FALSE(truncated.ok());

    const auto corrupt_path = path.string() + ".corrupt";
    bytes.back() = static_cast<char>(bytes.back() ^ 0x5a);
    {
        std::ofstream output(corrupt_path, std::ios::binary);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    auto corrupt = trace::read_trace_artifact(corrupt_path);
    REQUIRE_FALSE(corrupt.ok());
    REQUIRE(corrupt.status().code() == openocean::ErrorCode::kCacheCorrupt);

    const auto trailing_path = path.string() + ".trailing";
    bytes.back() = static_cast<char>(bytes.back() ^ 0x5a);
    bytes.push_back('x');
    {
        std::ofstream output(trailing_path, std::ios::binary);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    auto trailing = trace::read_trace_artifact(trailing_path);
    REQUIRE_FALSE(trailing.ok());

    std::filesystem::remove(path);
    std::filesystem::remove(truncated_path);
    std::filesystem::remove(corrupt_path);
    std::filesystem::remove(trailing_path);
}

TEST_CASE("TraceRecorder rejects unsafe event data and post-finish writes",
          "[trace][unit][defensive]") {
    const auto path = unique_trace_path("openocean-trace-validation");
    trace::TraceSessionConfig config;
    config.output_path = path;
    config.max_string_bytes = 16;
    trace::TraceRecorder recorder(config);

    auto bad = event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical,
                     std::string("bad\0name", 8));
    REQUIRE_FALSE(recorder.record(std::move(bad)).ok());

    auto oversized = event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical,
                           std::string(17, 'x'));
    REQUIRE_FALSE(recorder.record(std::move(oversized)).ok());

    auto empty_name =
        event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical, "");
    REQUIRE_FALSE(recorder.record(std::move(empty_name)).ok());

    auto too_many_attributes = event(trace::TraceChannel::kRuntime,
                                     trace::TraceImportance::kAuditCritical, "too-many-attributes");
    config.max_attributes_per_event = 0;
    trace::TraceRecorder limited(config);
    REQUIRE_FALSE(limited.record(std::move(too_many_attributes)).ok());

    REQUIRE(recorder.finish().ok());
    REQUIRE_FALSE(recorder
                      .record(event(trace::TraceChannel::kRuntime,
                                    trace::TraceImportance::kAuditCritical, "late"))
                      .ok());
    std::filesystem::remove(path);
}

TEST_CASE("TraceRecorder reports missing and unwritable output paths", "[trace][unit][defensive]") {
    trace::TraceSessionConfig missing;
    trace::TraceRecorder no_path(missing);
    REQUIRE_FALSE(no_path.finish().ok());

    trace::TraceSessionConfig unwritable;
    unwritable.output_path = unique_trace_path("missing-parent") / "trace.ootrace";
    trace::TraceRecorder bad_path(unwritable);
    const auto result = bad_path.finish();
    REQUIRE_FALSE(result.ok());
}

TEST_CASE("Trace artifact reader rejects malformed headers and limits",
          "[trace][unit][defensive]") {
    const auto source = unique_trace_path("openocean-trace-header-source");
    trace::TraceSessionConfig config;
    config.output_path = source;
    trace::TraceRecorder recorder(config);
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kArtifact,
                              trace::TraceImportance::kAuditCritical, "artifact.committed"))
                .ok());
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kControl, trace::TraceImportance::kTelemetry,
                              "control.sample"))
                .ok());
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kDiagnostic, trace::TraceImportance::kTelemetry,
                              "diagnostic.sample"))
                .ok());
    REQUIRE(recorder.finish().ok());
    const auto original = read_bytes(source);

    const auto missing = source.string() + ".missing";
    REQUIRE(trace::read_trace_artifact(missing).status().code() ==
            openocean::ErrorCode::kFileNotFound);

    trace::TraceReadLimits tiny_file;
    tiny_file.max_file_bytes = 1;
    REQUIRE(trace::read_trace_artifact(source, tiny_file).status().code() ==
            openocean::ErrorCode::kResourceExhausted);

    auto check_corrupt = [&](std::string suffix, auto mutate) {
        auto bytes = original;
        mutate(bytes);
        const auto path = std::filesystem::path(source.string() + std::move(suffix));
        write_bytes(path, bytes);
        const auto result = trace::read_trace_artifact(path);
        REQUIRE_FALSE(result.ok());
        std::filesystem::remove(path);
    };
    check_corrupt(".short", [](std::string& bytes) { bytes.resize(8); });
    check_corrupt(".magic", [](std::string& bytes) { bytes[0] = 'X'; });
    check_corrupt(".version", [](std::string& bytes) { put_u32(bytes, 8, 2); });
    check_corrupt(".header", [](std::string& bytes) { put_u32(bytes, 12, 0); });

    trace::TraceReadLimits no_events;
    no_events.max_events = 0;
    REQUIRE(trace::read_trace_artifact(source, no_events).status().code() ==
            openocean::ErrorCode::kResourceExhausted);

    std::filesystem::remove(source);
}

TEST_CASE("Trace artifact reader rejects malformed event bodies", "[trace][unit][defensive]") {
    const auto source = unique_trace_path("openocean-trace-body-source");
    trace::TraceSessionConfig config;
    config.output_path = source;
    trace::TraceRecorder recorder(config);
    REQUIRE(recorder
                .record(event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical,
                              "run.started"))
                .ok());
    REQUIRE(recorder.finish().ok());
    const auto original = read_bytes(source);

    auto check_body = [&](std::string suffix, std::string body) {
        auto bytes = original;
        replace_body(bytes, std::move(body));
        const auto path = std::filesystem::path(source.string() + std::move(suffix));
        write_bytes(path, bytes);
        const auto result = trace::read_trace_artifact(path);
        REQUIRE_FALSE(result.ok());
        REQUIRE(result.status().code() == openocean::ErrorCode::kCacheCorrupt);
        std::filesystem::remove(path);
    };

    check_body(".zero-length", std::string(4, '\0'));
    check_body(".truncated-length", std::string(2, '\0'));
    check_body(".invalid-json", single_event_body("{"));
    check_body(".not-object", single_event_body("[]"));
    check_body(".missing-fields", single_event_body("{}"));

    auto bytes = original;
    auto body = bytes.substr(136);
    auto unknown_channel = body;
    const auto channel = unknown_channel.find("\"channel\":\"runtime\"");
    REQUIRE(channel != std::string::npos);
    unknown_channel.replace(channel, 19, "\"channel\":\"unknown\"");
    check_body(".unknown-channel", unknown_channel);

    auto unknown_importance = body;
    const auto importance = unknown_importance.find("\"importance\":\"audit_critical\"");
    REQUIRE(importance != std::string::npos);
    unknown_importance.replace(importance, 29, "\"importance\":\"unknown_value_1\"");
    check_body(".unknown-importance", unknown_importance);

    const auto sequence = body.find("\"sequence\":1");
    REQUIRE(sequence != std::string::npos);
    body[sequence + 11] = '0';
    replace_body(bytes, body);
    const auto sequence_path = source.string() + ".sequence";
    write_bytes(sequence_path, bytes);
    REQUIRE_FALSE(trace::read_trace_artifact(sequence_path).ok());

    bytes = original;
    put_u64(bytes, 24, 0);
    const auto counts_path = source.string() + ".counts";
    write_bytes(counts_path, bytes);
    REQUIRE_FALSE(trace::read_trace_artifact(counts_path).ok());

    std::filesystem::remove(source);
    std::filesystem::remove(sequence_path);
    std::filesystem::remove(counts_path);
}

TEST_CASE("TraceRecorder enforces separate telemetry and critical byte budgets",
          "[trace][unit][defensive]") {
    const auto path = unique_trace_path("openocean-trace-byte-budget");
    trace::TraceSessionConfig config;
    config.output_path = path;
    config.max_telemetry_events = 10;
    config.max_critical_events = 10;
    config.max_telemetry_bytes = 1;
    config.max_critical_bytes = 1;
    trace::TraceRecorder recorder(config);

    REQUIRE(recorder
                .record(event(trace::TraceChannel::kNode, trace::TraceImportance::kTelemetry,
                              "telemetry-too-large"))
                .ok());
    const auto critical =
        recorder.record(event(trace::TraceChannel::kRuntime, trace::TraceImportance::kAuditCritical,
                              "critical-too-large"));
    REQUIRE_FALSE(critical.ok());
    REQUIRE(critical.code() == openocean::ErrorCode::kResourceExhausted);

    auto finished = recorder.finish();
    REQUIRE(finished.ok());
    REQUIRE(finished.value().event_count == 0);
    REQUIRE(finished.value().dropped_telemetry_events == 1);
    REQUIRE(finished.value().rejected_critical_events == 1);
    std::filesystem::remove(path);
}

TEST_CASE("TraceRecorder assigns a single ordered sequence under concurrency",
          "[trace][unit][concurrency]") {
    const auto path = unique_trace_path("openocean-trace-concurrent");
    trace::TraceSessionConfig config;
    config.output_path = path;
    config.max_telemetry_events = 800;
    config.max_telemetry_bytes = 8U * 1024U * 1024U;
    trace::TraceRecorder recorder(config);

    std::vector<std::thread> threads;
    std::atomic<int> failures{0};
    for (int worker = 0; worker < 8; ++worker) {
        threads.emplace_back([&recorder, &failures, worker] {
            for (int index = 0; index < 100; ++index) {
                auto value = event(trace::TraceChannel::kScheduler,
                                   trace::TraceImportance::kTelemetry, "scheduler.sample");
                value.attributes["worker"] = std::to_string(worker);
                value.attributes["index"] = std::to_string(index);
                if (!recorder.record(std::move(value)).ok()) {
                    failures.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& thread : threads) thread.join();
    REQUIRE(failures.load(std::memory_order_relaxed) == 0);

    auto finished = recorder.finish();
    REQUIRE(finished.ok());
    REQUIRE(finished.value().event_count == 800);
    auto loaded = trace::read_trace_artifact(path);
    REQUIRE(loaded.ok());
    REQUIRE(loaded.value().events.size() == 800);
    for (std::size_t index = 0; index < loaded.value().events.size(); ++index) {
        REQUIRE(loaded.value().events[index].sequence == index + 1);
    }
    std::filesystem::remove(path);
}

TEST_CASE("Trace encoder preserves canonical v1 JSON bytes including escaping",
          "[trace][unit][identity]") {
    const auto path = unique_trace_path("trace-canonical");
    trace::TraceSessionConfig config;
    config.output_path = path;
    trace::TraceRecorder recorder(config);
    auto value =
        event(trace::TraceChannel::kNode, trace::TraceImportance::kAuditCritical, "node.\"水声\"");
    value.monotonic_ns = 42;
    value.thread_id = 7;
    value.span_id = "frame\\child";
    value.attributes = {{"a\tkey", "value\nline"}, {"unicode", "声场"}, {"plain", "ascii / path"}};
    REQUIRE(recorder.record(value).ok());
    const auto finished = recorder.finish();
    REQUIRE(finished.ok());
    const nlohmann::json canonical = {{"sequence", 1},
                                      {"monotonic_ns", 42},
                                      {"thread_id", 7},
                                      {"channel", "node"},
                                      {"importance", "audit_critical"},
                                      {"name", value.name},
                                      {"run_id", value.run_id},
                                      {"node_id", value.node_id},
                                      {"span_id", value.span_id},
                                      {"parent_span_id", value.parent_span_id},
                                      {"attributes", value.attributes}};
    const auto bytes = read_bytes(path);
    REQUIRE(bytes.substr(136) == single_event_body(canonical.dump()));
    REQUIRE(trace::read_trace_artifact(path).ok());
    std::filesystem::remove(path);
}

TEST_CASE("Trace storage enforces the byte limit on stream content", "[trace][unit][stability]") {
    // A stream larger than its earlier filesystem metadata must still be bounded.
    std::istringstream grown(std::string(128, 'x'));
    const auto rejected = trace::detail::read_trace_bytes(grown, 64);
    REQUIRE_FALSE(rejected.ok());
    REQUIRE(rejected.status().code() == openocean::ErrorCode::kResourceExhausted);
    std::istringstream exact(std::string(64, 'x'));
    const auto accepted = trace::detail::read_trace_bytes(exact, 64);
    REQUIRE(accepted.ok());
    REQUIRE(accepted.value() == std::string(64, 'x'));
    std::istringstream empty;
    REQUIRE(trace::detail::read_trace_bytes(empty, 0).ok());
    std::istringstream broken("incomplete");
    broken.setstate(std::ios::badbit);
    REQUIRE(trace::detail::read_trace_bytes(broken, 64).status().code() ==
            openocean::ErrorCode::kIoError);
}
