#include "openocean/runtime/execution_context.hpp"
#include "openocean/runtime/run_context.hpp"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using openocean::runtime::ActivationContext;
using openocean::runtime::ContextAddress;
using openocean::runtime::ContextSegmentKind;
using openocean::runtime::RunContext;

namespace {

RunContext::DataPayload bytes(std::string text) {
    return {text.begin(), text.end()};
}

std::string text(const RunContext::DataPayload& payload) {
    return {payload.begin(), payload.end()};
}

}  // namespace

TEST_CASE("ContextAddress is deterministic and preserves parent hierarchy",
          "[runtime][context]") {
    const auto root = ContextAddress::root();
    auto call = root.child(ContextSegmentKind::kCallFrame, "call/site-a");
    REQUIRE(call.ok());
    auto iteration = call.value().child(ContextSegmentKind::kLoopIteration, "7");
    REQUIRE(iteration.ok());

    REQUIRE(iteration.value().parent().has_value());
    REQUIRE(iteration.value().parent().value() == call.value());
    REQUIRE(iteration.value().canonical() ==
            "root:4:root/call:11:call/site-a/iteration:1:7");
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

TEST_CASE("ActivationContext commits atomically into its logical scope",
          "[runtime][context]") {
    RunContext run("run-context", "workflow");
    auto first = ContextAddress::root().child(ContextSegmentKind::kLoopIteration, "0");
    auto second = ContextAddress::root().child(ContextSegmentKind::kLoopIteration, "1");
    REQUIRE(first.ok());
    REQUIRE(second.ok());

    ActivationContext activation_a(run, first.value(), "activation-a", "node");
    REQUIRE(activation_a.publish_address() == first.value());
    REQUIRE(activation_a.address().segments().back().kind ==
            ContextSegmentKind::kNodeActivation);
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
