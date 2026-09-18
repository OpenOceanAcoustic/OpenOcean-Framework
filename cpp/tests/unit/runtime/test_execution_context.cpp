#include <catch2/catch_test_macros.hpp>
#include <string>
#include <vector>

#include "openocean/runtime/execution_context.hpp"
#include "openocean/runtime/run_context.hpp"

using openocean::runtime::ActivationContext;
using openocean::runtime::ContextAddress;
using openocean::runtime::ContextSegmentKind;
using openocean::runtime::RunContext;

namespace {

RunContext::DataPayload bytes(std::string text) { return {text.begin(), text.end()}; }

std::string text(const RunContext::DataPayload& payload) {
    return {payload.begin(), payload.end()};
}

}  // namespace

TEST_CASE("ContextAddress is deterministic and preserves parent hierarchy", "[runtime][context]") {
    const auto root = ContextAddress::root();
    auto call = root.child(ContextSegmentKind::kCallFrame, "call/site-a");
    REQUIRE(call.ok());
    auto iteration = call.value().child(ContextSegmentKind::kLoopIteration, "7");
    REQUIRE(iteration.ok());

    REQUIRE(iteration.value().parent().has_value());
    REQUIRE(iteration.value().parent().value() == call.value());
    REQUIRE(iteration.value().canonical() == "root:4:root/call:11:call/site-a/iteration:1:7");
    REQUIRE(iteration.value().digest() ==
            ContextAddress::from_segments(iteration.value().segments()).value().digest());
}

TEST_CASE("ContextAddress rejects invalid and oversized segments",
          "[runtime][context][defensive]") {
    const auto root = ContextAddress::root();
    REQUIRE(root.child(ContextSegmentKind::kRoot, "nested").is_error());
    REQUIRE(root.child(ContextSegmentKind::kBranch, "").is_error());
    REQUIRE(root.child(ContextSegmentKind::kBranch, std::string("bad\0id", 6)).is_error());
    REQUIRE(root.child(ContextSegmentKind::kBranch, std::string(129, 'x')).is_error());
}

TEST_CASE("ActivationContext commits atomically into its logical scope", "[runtime][context]") {
    RunContext run("run-context", "workflow");
    auto first = ContextAddress::root().child(ContextSegmentKind::kLoopIteration, "0");
    auto second = ContextAddress::root().child(ContextSegmentKind::kLoopIteration, "1");
    REQUIRE(first.ok());
    REQUIRE(second.ok());

    ActivationContext activation_a(run, first.value(), "activation-a", "node");
    REQUIRE(activation_a.publish_address() == first.value());
    REQUIRE(activation_a.address().segments().back().kind == ContextSegmentKind::kNodeActivation);
    REQUIRE(activation_a.address().segments().back().value == "node");
    activation_a.put_data("out", "schema", "json", bytes("first"));
    REQUIRE_FALSE(run.has_data(first.value(), "node", "out", "schema", "json"));
    REQUIRE(activation_a.commit().ok());

    ActivationContext activation_b(run, second.value(), "activation-b", "node");
    activation_b.put_data("out", "schema", "json", bytes("second"));
    REQUIRE(activation_b.commit().ok());

    REQUIRE(text(run.get_data(first.value(), "node", "out", "schema", "json")) == "first");
    REQUIRE(text(run.get_data(second.value(), "node", "out", "schema", "json")) == "second");
}

TEST_CASE("ActivationContext rollback and destructor never publish staged output",
          "[runtime][context][defensive]") {
    RunContext run("run-rollback", "workflow");
    auto branch = ContextAddress::root().child(ContextSegmentKind::kBranch, "else");
    REQUIRE(branch.ok());

    {
        ActivationContext activation(run, branch.value(), "activation-x", "node");
        activation.put_data("out", "schema", "json", bytes("partial"));
        activation.rollback();
        REQUIRE_FALSE(activation.commit().ok());
    }

    REQUIRE_FALSE(run.has_data(branch.value(), "node", "out", "schema", "json"));

    {
        ActivationContext activation(run, branch.value(), "activation-y", "node");
        activation.put_data("out", "schema", "json", bytes("partial"));
    }

    REQUIRE_FALSE(run.has_data(branch.value(), "node", "out", "schema", "json"));
}

TEST_CASE("Context ownership uses segment ancestry rather than textual prefixes",
          "[runtime][structured]") {
    const auto root = ContextAddress::root();
    auto combined = root.child(ContextSegmentKind::kCallFrame, "a/b");
    auto first = root.child(ContextSegmentKind::kCallFrame, "a");
    REQUIRE(combined.ok());
    REQUIRE(first.ok());
    auto nested = first.value().child(ContextSegmentKind::kCallFrame, "b");
    REQUIRE(nested.ok());
    CHECK(combined.value() != nested.value());
    CHECK_FALSE(first.value().is_ancestor_of(combined.value()));
    CHECK(first.value().is_ancestor_of(nested.value()));
    CHECK_FALSE(first.value().is_ancestor_of(first.value(), false));
}

TEST_CASE("Activation staged outputs keep delimiter-bearing schemas independent",
          "[runtime][structured]") {
    RunContext context("staged", "structured");
    ActivationContext activation(context, ContextAddress::root(), "activation", "node");
    const std::string separator(1, '\x1f');
    activation.put_data("pin" + separator + "schema", "tail", "type", {1});
    activation.put_data("pin", "schema" + separator + "tail", "type", {2});
    REQUIRE(activation.commit().ok());
    CHECK(context.checkpoint_data().size() == 2);
}

TEST_CASE("Activation rejects malformed output addresses before publishing the batch",
          "[runtime][structured]") {
    RunContext context("batch", "structured");
    ActivationContext activation(context, ContextAddress::root(), "activation", "node");
    activation.put_data("valid", "schema", "type", {1});
    activation.put_data("invalid", "", "type", {2});
    CHECK_FALSE(activation.commit().ok());
    CHECK(context.checkpoint_data().empty());
}

TEST_CASE("Cancelled activation commit leaves previous values and other scopes intact",
          "[runtime][performance][defensive]") {
    RunContext context("cancel-commit", "generic");
    context.put_data("node", "out", "schema", "json", bytes("previous"));
    context.put_data("other", "out", "schema", "json", bytes("unrelated"));
    ActivationContext activation(context, ContextAddress::root(), "activation", "node");
    activation.put_data("out", "schema", "json", bytes("uncommitted"));
    context.request_cancel();
    const auto result = activation.commit();
    REQUIRE_FALSE(result.ok());
    REQUIRE(result.code() == openocean::ErrorCode::kCancelled);
    REQUIRE(text(context.get_data("node", "out", "schema", "json")) == "previous");
    REQUIRE(text(context.get_data("other", "out", "schema", "json")) == "unrelated");
}

TEST_CASE("Address scope budget is independent of callable depth", "[runtime][context][depth]") {
    auto address = ContextAddress::root();
    for (std::size_t index = 1; index < ContextAddress::kMaxDepth; ++index) {
        auto next = address.child(ContextSegmentKind::kCallFrame, std::to_string(index));
        REQUIRE(next.ok());
        address = std::move(next).value();
    }
    CHECK(address.segments().size() == 256);
    CHECK(ContextAddress::from_segments(address.segments()).ok());
    CHECK_FALSE(address.child(ContextSegmentKind::kNodeActivation, "over").ok());
    auto oversized = address.segments();
    oversized.push_back({ContextSegmentKind::kNodeActivation, "over"});
    CHECK_FALSE(ContextAddress::from_segments(std::move(oversized)).ok());
}
