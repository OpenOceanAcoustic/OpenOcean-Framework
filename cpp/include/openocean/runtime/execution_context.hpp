#pragma once

#include "openocean/base/result.hpp"
#include "openocean/base/status.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openocean::runtime {

class RunContext;

enum class ContextSegmentKind : std::uint8_t {
    kRoot = 0,
    kEvent,
    kCallFrame,
    kBranch,
    kLoopIteration,
    kNodeActivation,
};

[[nodiscard]] std::string_view to_string(ContextSegmentKind kind) noexcept;

struct ContextSegment {
    ContextSegmentKind kind = ContextSegmentKind::kRoot;
    std::string value;

    [[nodiscard]] bool operator==(const ContextSegment&) const = default;
};

class ContextAddress {
public:
    static constexpr std::size_t kMaxDepth = 64;
    static constexpr std::size_t kMaxSegmentBytes = 128;

    [[nodiscard]] static ContextAddress root();
    [[nodiscard]] static Result<ContextAddress> from_segments(
        std::vector<ContextSegment> segments) noexcept;

    [[nodiscard]] Result<ContextAddress> child(ContextSegmentKind kind,
                                               std::string value) const noexcept;
    [[nodiscard]] std::optional<ContextAddress> parent() const;
    [[nodiscard]] const std::vector<ContextSegment>& segments() const noexcept {
        return segments_;
    }
    [[nodiscard]] std::string canonical() const;
    [[nodiscard]] std::string digest() const;

    [[nodiscard]] bool operator==(const ContextAddress&) const = default;

private:
    explicit ContextAddress(std::vector<ContextSegment> segments)
        : segments_(std::move(segments)) {}

    std::vector<ContextSegment> segments_;
};

using ActivationId = std::string;

struct ExecutionToken {
    ActivationId activation_id;
    ContextAddress context = ContextAddress::root();
    std::string source_node_id;
    std::string source_exec_pin;
    std::string target_node_id;
    std::string target_exec_pin;
    std::uint64_t sequence = 0;
    std::optional<std::int64_t> simulation_time_ns;
    std::int32_t priority = 0;

    [[nodiscard]] bool operator==(const ExecutionToken&) const = default;
};

class ActivationContext {
public:
    using DataPayload = std::vector<std::uint8_t>;

    ActivationContext(RunContext& run_context,
                      ContextAddress address,
                      ActivationId activation_id,
                      std::string node_id);
    ActivationContext(const ActivationContext&) = delete;
    ActivationContext& operator=(const ActivationContext&) = delete;
    ~ActivationContext();

    void put_data(std::string pin_id,
                  std::string schema_id,
                  std::string type_id,
                  DataPayload payload);
    [[nodiscard]] Status commit() noexcept;
    void rollback() noexcept;

    [[nodiscard]] const ContextAddress& address() const noexcept { return activation_address_; }
    [[nodiscard]] const ContextAddress& publish_address() const noexcept {
        return publish_address_;
    }
    [[nodiscard]] const ActivationId& activation_id() const noexcept { return activation_id_; }
    [[nodiscard]] const std::string& node_id() const noexcept { return node_id_; }
    [[nodiscard]] bool committed() const noexcept { return committed_; }

private:
    struct StagedData {
        std::string pin_id;
        std::string schema_id;
        std::string type_id;
        DataPayload payload;
    };

    RunContext* run_context_ = nullptr;
    ContextAddress publish_address_ = ContextAddress::root();
    ContextAddress activation_address_ = ContextAddress::root();
    Status address_status_ = Status::Ok();
    ActivationId activation_id_;
    std::string node_id_;
    std::map<std::string, StagedData> staged_data_;
    bool committed_ = false;
    bool rolled_back_ = false;
};

}  // namespace openocean::runtime
