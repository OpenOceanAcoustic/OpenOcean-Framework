#include <catch2/catch_test_macros.hpp>
#include <type_traits>
#include <unordered_set>

#include "openocean/contracts/identifiers.hpp"
using namespace openocean::contracts;
static_assert(!std::is_convertible_v<RunId, SessionId>);
static_assert(!std::is_convertible_v<std::string, NodeId>);
TEST_CASE("Identity types preserve Unicode and separators", "[structured][identity]") {
    NodeId id{std::string("海洋::a|b@c")};
    REQUIRE(id.value() == "海洋::a|b@c");
    std::unordered_set<NodeId> values{id};
    REQUIRE(values.contains(id));
    REQUIRE_FALSE(NodeId::parse("").ok());
    REQUIRE_FALSE(NodeId::parse(std::string("a\0b", 3)).ok());
}
