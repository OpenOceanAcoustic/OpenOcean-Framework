#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/simulation/checkpoint.hpp"

using namespace openocean;

namespace {

struct TempRoot {
    TempRoot() {
        path = std::filesystem::temp_directory_path() /
               ("openocean_sim_checkpoint_" +
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(path);
    }
    ~TempRoot() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    std::filesystem::path path;
};

std::string digest_bytes(const std::vector<std::uint8_t>& bytes) {
    hashing::HashBuilder builder;
    builder.update(bytes.data(), bytes.size());
    return builder.finalize().to_hex();
}

simulation::SimulationEvent event(std::string id, std::int64_t time, std::uint64_t sequence) {
    std::vector<std::uint8_t> payload{1};
    return {.event_id = std::move(id),
            .target_node_id = "node",
            .target_pin_id = "pin",
            .time = simulation::SimTime::from_nanoseconds(time).value(),
            .sequence = sequence,
            .payload = payload,
            .payload_digest = digest_bytes(payload)};
}

simulation::SimulationCheckpoint checkpoint() {
    simulation::SimulationCheckpoint value;
    value.run_id = "run";
    value.graph_id = "graph";
    value.plan_id = "plan";
    value.blueprint_digest = "blueprint";
    value.version_lock_digest = "versions";
    value.current_time_ns = 10;
    value.next_sequence = 9;
    value.processed_events = 3;
    value.pending_events = {event("later", 20, 8), event("earlier", 10, 7)};
    value.clock_cursors = {{"clock-b", 9}, {"clock-a", 4}};
    value.external_event_log_path = "events.ndjson";
    value.external_event_log_digest = "external-digest";
    value.external_event_log_cursor = 2;
    value.node_states = {
        {"node-b", "state.b", 1, digest_bytes({4, 5}), {4, 5}, {}},
        {"node-a", "state.a", 2, "digest-a", {}, R"({"uri":"artifact://state-a"})"}};
    value.language_states = {
        {{contracts::RunId("run"), runtime::ContextAddress::root(), contracts::StateId("counter")},
         "bytes.v1",
         "bytes",
         digest_bytes({7}),
         {7}}};
    return value;
}

}  // namespace

TEST_CASE("simulation checkpoint round trips with deterministic canonical ordering",
          "[unit][simulation][checkpoint][roundtrip]") {
    TempRoot temp;
    auto value = checkpoint();
    const auto path = temp.path / "checkpoint.json";
    REQUIRE(simulation::write_simulation_checkpoint(path, value).ok());
    auto loaded = simulation::read_simulation_checkpoint(path);
    REQUIRE(loaded.ok());
    REQUIRE(loaded.value() == value);

    const auto second = temp.path / "checkpoint-2.json";
    REQUIRE(simulation::write_simulation_checkpoint(second, loaded.value()).ok());
    std::ifstream one(path, std::ios::binary), two(second, std::ios::binary);
    REQUIRE(std::string(std::istreambuf_iterator<char>(one), {}) ==
            std::string(std::istreambuf_iterator<char>(two), {}));
}

TEST_CASE("simulation checkpoint rejects invalid identity ordering and state representation",
          "[unit][simulation][checkpoint][defensive]") {
    auto value = checkpoint();
    value.run_id.clear();
    REQUIRE_FALSE(value.validate().ok());
    value = checkpoint();
    value.current_time_ns = -1;
    REQUIRE_FALSE(value.validate().ok());
    value = checkpoint();
    value.next_sequence = 0;
    REQUIRE_FALSE(value.validate().ok());
    value = checkpoint();
    value.pending_events.push_back(event("duplicate", 30, 7));
    REQUIRE_FALSE(value.validate().ok());
    value = checkpoint();
    value.node_states.push_back(value.node_states.front());
    REQUIRE_FALSE(value.validate().ok());
    value = checkpoint();
    value.node_states.front().inline_bytes.assign(64 * 1024 + 1, 0);
    REQUIRE_FALSE(value.validate().ok());
    value = checkpoint();
    value.node_states.front().artifact_descriptor_json = "{}";
    REQUIRE_FALSE(value.validate().ok());
    value = checkpoint();
    value.external_event_log_path = std::string("bad\0path", 8);
    REQUIRE_FALSE(value.validate().ok());
}

TEST_CASE("simulation checkpoint detects tampering truncation size and unknown versions",
          "[unit][simulation][checkpoint][persistence]") {
    TempRoot temp;
    const auto path = temp.path / "checkpoint.json";
    REQUIRE(simulation::write_simulation_checkpoint(path, checkpoint()).ok());

    std::string body;
    {
        std::ifstream input(path, std::ios::binary);
        body.assign(std::istreambuf_iterator<char>(input), {});
    }
    body.replace(body.find("blueprint"), std::string("blueprint").size(), "tampered!");
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << body;
    }
    REQUIRE_FALSE(simulation::read_simulation_checkpoint(path).ok());

    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << "{\"contract\":";
    }
    REQUIRE_FALSE(simulation::read_simulation_checkpoint(path).ok());

    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << std::string(128, 'x');
    }
    REQUIRE_FALSE(simulation::read_simulation_checkpoint(path, 64).ok());

    REQUIRE(simulation::write_simulation_checkpoint(path, checkpoint()).ok());
    {
        std::ifstream valid(path, std::ios::binary);
        body.assign(std::istreambuf_iterator<char>(valid), {});
    }
    body.replace(body.find("openocean.simulation_checkpoint"),
                 std::string("openocean.simulation_checkpoint").size(),
                 "unknown.checkpoint.contract");
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << body;
    }
    REQUIRE_FALSE(simulation::read_simulation_checkpoint(path).ok());
}

TEST_CASE("simulation checkpoint verifies inline state and event payload digests",
          "[unit][simulation][checkpoint][digest]") {
    auto value = checkpoint();
    value.node_states.front().inline_bytes.front() ^= 0xff;
    REQUIRE_FALSE(value.validate().ok());

    value = checkpoint();
    value.pending_events.front().payload.front() ^= 0xff;
    REQUIRE_FALSE(value.validate().ok());

    value = checkpoint();
    value.pending_events.front().payload_digest.clear();
    REQUIRE_FALSE(value.validate().ok());

    value = checkpoint();
    value.pending_events.front().payload.clear();
    value.pending_events.front().payload_digest.clear();
    REQUIRE(value.validate().ok());
}

TEST_CASE("simulation checkpoint validates scheduler frontier invariants",
          "[unit][simulation][checkpoint][frontier]") {
    auto value = checkpoint();
    value.pending_events.front().time = simulation::SimTime::from_nanoseconds(9).value();
    REQUIRE_FALSE(value.validate().ok());

    value = checkpoint();
    value.next_sequence = 8;
    REQUIRE_FALSE(value.validate().ok());
}

TEST_CASE("simulation checkpoint requires paired external event log metadata",
          "[unit][simulation][checkpoint][external-log]") {
    auto value = checkpoint();
    value.external_event_log_digest.clear();
    REQUIRE_FALSE(value.validate().ok());

    value = checkpoint();
    value.external_event_log_path.clear();
    REQUIRE_FALSE(value.validate().ok());

    value = checkpoint();
    value.external_event_log_path.clear();
    value.external_event_log_digest.clear();
    REQUIRE(value.validate().ok());
}
