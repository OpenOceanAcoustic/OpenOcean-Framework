#include "openocean/concurrency/pause_token.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace openocean::concurrency;

TEST_CASE("PauseTokenSource: pause and resume state propagates to copied tokens",
          "[concurrency][unit][defensive]") {
    PauseTokenSource source;
    const auto token = source.token();

    REQUIRE_FALSE(token.is_pause_requested());
    REQUIRE_FALSE(token.is_resume_requested());
    REQUIRE(token.reason().empty());
    REQUIRE(token.checkpoint_id().empty());

    source.request_pause("operator checkpoint");
    source.set_checkpoint_id("checkpoint-1");

    REQUIRE(source.is_pause_requested());
    REQUIRE_FALSE(source.is_resume_requested());
    REQUIRE(token.is_pause_requested());
    REQUIRE(token.reason() == "operator checkpoint");
    REQUIRE(token.checkpoint_id() == "checkpoint-1");

    source.request_resume();

    REQUIRE_FALSE(source.is_pause_requested());
    REQUIRE(source.is_resume_requested());
    REQUIRE_FALSE(token.is_pause_requested());
    REQUIRE(token.is_resume_requested());
}
