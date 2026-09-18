#include <catch2/catch_test_macros.hpp>

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/simulation/stateful_executor.hpp"

using namespace openocean;

namespace {

hashing::Digest digest_bytes(const std::vector<std::uint8_t>& bytes) {
    hashing::HashBuilder builder;
    builder.update(bytes.data(), bytes.size());
    return builder.finalize();
}
class CountingExecutor final : public simulation::StatefulExecutor {
public:
    Result<simulation::ActivationResult> activate(const simulation::SimulationEvent& event,
                                                  runtime::RunContext&) override {
        ++count_;
        return Result<simulation::ActivationResult>::Ok({{}, event.payload_digest, state_digest()});
    }

    hashing::Digest state_digest() const override {
        const std::vector<std::uint8_t> bytes{count_};
        return digest_bytes(bytes);
    }

    Result<simulation::StateCheckpointPayload> checkpoint() const override {
        std::vector<std::uint8_t> bytes{count_};
        return Result<simulation::StateCheckpointPayload>::Ok(
            {"test.counter", 1, bytes, digest_bytes(bytes)});
    }

    Status restore(const simulation::StateCheckpointPayload& payload) override {
        auto status = payload.validate();
        if (!status.ok()) return status;
        count_ = payload.bytes.front();
        return Status::Ok();
    }

    Status finalize() override { return Status::Ok(); }

private:
    std::uint8_t count_ = 0;
};

}  // namespace

TEST_CASE("state checkpoint payload validates schema bounds and digest",
          "[unit][simulation][stateful][defensive]") {
    std::vector<std::uint8_t> bytes{1, 2, 3};
    simulation::StateCheckpointPayload payload{"schema.counter", 1, bytes, digest_bytes(bytes)};
    REQUIRE(payload.validate().ok());

    payload.schema_id.clear();
    REQUIRE_FALSE(payload.validate().ok());
    payload.schema_id = std::string("bad\0schema", 10);
    REQUIRE_FALSE(payload.validate().ok());
    payload.schema_id = "schema.counter";
    payload.schema_version = 0;
    REQUIRE_FALSE(payload.validate().ok());
    payload.schema_version = 1;
    payload.digest = {};
    REQUIRE_FALSE(payload.validate().ok());
}

TEST_CASE("stateful executor registry creates isolated instances and rejects bad factories",
          "[unit][simulation][stateful][registry]") {
    simulation::StatefulExecutorFactoryRegistry registry;
    REQUIRE_FALSE(
        registry
            .register_factory(std::string{}, [] { return std::make_unique<CountingExecutor>(); })
            .ok());
    REQUIRE_FALSE(registry.register_factory("counter", {}).ok());
    REQUIRE(
        registry.register_factory("counter", [] { return std::make_unique<CountingExecutor>(); })
            .ok());
    REQUIRE_FALSE(
        registry.register_factory("counter", [] { return std::make_unique<CountingExecutor>(); })
            .ok());

    auto first = registry.create("counter");
    auto second = registry.create("counter");
    REQUIRE(first.ok());
    REQUIRE(second.ok());
    REQUIRE(first.value().get() != second.value().get());
    REQUIRE_FALSE(registry.create("missing").ok());

    simulation::StatefulExecutorFactoryRegistry null_product;
    REQUIRE(null_product
                .register_factory("null",
                                  [] { return std::unique_ptr<simulation::StatefulExecutor>{}; })
                .ok());
    REQUIRE_FALSE(null_product.create("null").ok());
}
