#include "openocean/trace/trace_recorder.hpp"

#include <catch2/catch_test_macros.hpp>

namespace trace = openocean::trace;

namespace {

trace::TraceEvent make_event(std::uint64_t sequence,
                             trace::TraceChannel channel,
                             std::string name,
                             std::string node_id) {
    trace::TraceEvent event;
    event.sequence = sequence;
    event.channel = channel;
    event.name = std::move(name);
    event.node_id = std::move(node_id);
    return event;
}

trace::TraceArtifact fixture() {
    trace::TraceArtifact artifact;
    artifact.summary.event_count = 5;
    artifact.summary.payload_digest = "digest";
    artifact.events = {
        make_event(1, trace::TraceChannel::kRuntime, "run.started", ""),
        make_event(2, trace::TraceChannel::kNode, "node.started", "node-a"),
        make_event(3, trace::TraceChannel::kCache, "cache.miss", "node-a"),
        make_event(4, trace::TraceChannel::kNode, "node.finished", "node-a"),
        make_event(5, trace::TraceChannel::kNode, "node.finished", "node-b"),
    };
    return artifact;
}

}  // namespace

TEST_CASE("Trace query pages matching events without losing sequence position",
          "[trace][query]") {
    trace::TraceEventQuery query;
    query.after_sequence = 1;
    query.limit = 1;
    query.channels = {trace::TraceChannel::kNode};
    query.node_id = "node-a";

    auto first = trace::query_trace_artifact(fixture(), query);
    REQUIRE(first.ok());
    REQUIRE(first.value().events.size() == 1);
    REQUIRE(first.value().events.front().sequence == 2);
    REQUIRE(first.value().next_sequence == 2);
    REQUIRE_FALSE(first.value().exhausted);
    REQUIRE(first.value().summary.payload_digest == "digest");

    query.after_sequence = first.value().next_sequence;
    auto second = trace::query_trace_artifact(fixture(), query);
    REQUIRE(second.ok());
    REQUIRE(second.value().events.size() == 1);
    REQUIRE(second.value().events.front().sequence == 4);
    REQUIRE(second.value().next_sequence == 4);
    REQUIRE(second.value().exhausted);
}

TEST_CASE("Trace query combines channel node and event-name filters",
          "[trace][query]") {
    trace::TraceEventQuery query;
    query.channels = {trace::TraceChannel::kNode};
    query.node_id = "node-a";
    query.event_name = "node.finished";

    auto page = trace::query_trace_artifact(fixture(), query);
    REQUIRE(page.ok());
    REQUIRE(page.value().events.size() == 1);
    REQUIRE(page.value().events.front().sequence == 4);
    REQUIRE(page.value().exhausted);
}

TEST_CASE("Trace query rejects unsafe limits and invalid artifact ordering",
          "[trace][query][defensive]") {
    trace::TraceEventQuery zero;
    zero.limit = 0;
    REQUIRE_FALSE(trace::query_trace_artifact(fixture(), zero).ok());

    trace::TraceEventQuery oversized;
    oversized.limit = 1001;
    REQUIRE_FALSE(trace::query_trace_artifact(fixture(), oversized).ok());

    auto unordered = fixture();
    unordered.events[3].sequence = 2;
    REQUIRE_FALSE(trace::query_trace_artifact(unordered, {}).ok());
}

TEST_CASE("Trace query preserves cursor when no later event matches",
          "[trace][query]") {
    trace::TraceEventQuery query;
    query.after_sequence = 5;
    query.event_name = "missing";
    auto page = trace::query_trace_artifact(fixture(), query);
    REQUIRE(page.ok());
    REQUIRE(page.value().events.empty());
    REQUIRE(page.value().next_sequence == 5);
    REQUIRE(page.value().exhausted);
}
