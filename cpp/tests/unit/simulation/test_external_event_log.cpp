#include "openocean/simulation/external_event_log.hpp"
#include "openocean/hashing/hash_builder.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>

namespace {

using namespace openocean;
using namespace openocean::simulation;

std::string payload_digest(const std::vector<std::uint8_t>& bytes) {
    hashing::HashBuilder builder;
    builder.update(bytes.data(), bytes.size());
    return builder.finalize().to_hex();
}

SimulationEvent external_event(std::uint64_t sequence, std::int64_t time_ns) {
    SimulationEvent event;
    event.event_id = "external." + std::to_string(sequence);
    event.target_node_id = "receiver";
    event.target_pin_id = "trigger";
    event.time = SimTime::from_nanoseconds(time_ns).value();
    event.sequence = sequence;
    event.payload = {1, 2, static_cast<std::uint8_t>(sequence)};
    event.payload_digest = payload_digest(event.payload);
    event.external = true;
    return event;
}

std::filesystem::path temp_log(std::string_view name) {
    auto root = std::filesystem::temp_directory_path() / "openocean-pbe04-tests";
    std::filesystem::create_directories(root);
    return root / name;
}

}  // namespace

TEST_CASE("external event log persists assigned order and replays deterministically",
          "[simulation][external-events]") {
    const auto path = temp_log("roundtrip.ooevents");
    std::filesystem::remove(path);
    ExternalEventLogWriter writer(path);
    REQUIRE(writer.append(external_event(10, 5)).ok());
    REQUIRE(writer.append(external_event(11, 5)).ok());

    auto read = read_external_event_log(path);
    REQUIRE(read.ok());
    REQUIRE(read.value().records.size() == 2);
    CHECK(read.value().records[0].event.sequence == 10);
    CHECK(read.value().records[1].previous_digest ==
          read.value().records[0].record_digest);
    CHECK(read.value().content_digest == writer.log().content_digest);
}

TEST_CASE("external event log rejects unsafe or non-monotonic admission",
          "[simulation][external-events][defensive]") {
    const auto path = temp_log("rejected.ooevents");
    std::filesystem::remove(path);
    ExternalEventLogWriter writer(path, 4096);
    auto event = external_event(2, 0);
    REQUIRE(writer.append(event).ok());
    CHECK_FALSE(writer.append(event).ok());
    event.sequence = 3;
    event.payload_digest = "wrong";
    CHECK_FALSE(writer.append(event).ok());
}

TEST_CASE("external event log detects tampering and byte budget exhaustion",
          "[simulation][external-events][defensive]") {
    const auto path = temp_log("tampered.ooevents");
    std::filesystem::remove(path);
    ExternalEventLogWriter writer(path);
    REQUIRE(writer.append(external_event(1, 0)).ok());

    std::ifstream input(path, std::ios::binary);
    std::string body((std::istreambuf_iterator<char>(input)), {});
    const auto offset = body.find("receiver");
    REQUIRE(offset != std::string::npos);
    body[offset] = 'R';
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << body;
    output.close();
    CHECK_FALSE(read_external_event_log(path).ok());
    CHECK_FALSE(read_external_event_log(path, 8).ok());
}
