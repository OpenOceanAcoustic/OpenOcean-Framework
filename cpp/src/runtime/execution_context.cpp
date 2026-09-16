#include "openocean/runtime/execution_context.hpp"

#include <algorithm>
#include <utility>

#include "openocean/hashing/hash_builder.hpp"
#include "openocean/runtime/run_context.hpp"

namespace openocean::runtime {
namespace {

Status invalid_context(std::string message) {
    return Status::Error(ErrorCode::kInvalidArgument, std::move(message),
                         "runtime.execution_context");
}

bool invalid_segment_value(std::string_view value) {
    return value.empty() || value.size() > ContextAddress::kMaxSegmentBytes ||
           value.find('\0') != std::string_view::npos;
}

std::tuple<std::string, std::string, std::string> staged_key(std::string_view pin_id,
                                                             std::string_view schema_id,
                                                             std::string_view type_id) {
    return {std::string(pin_id), std::string(schema_id), std::string(type_id)};
}

}  // namespace

std::string_view to_string(ContextSegmentKind kind) noexcept {
    switch (kind) {
        case ContextSegmentKind::kRoot:
            return "root";
        case ContextSegmentKind::kEvent:
            return "event";
        case ContextSegmentKind::kCallFrame:
            return "call";
        case ContextSegmentKind::kBranch:
            return "branch";
        case ContextSegmentKind::kLoopIteration:
            return "iteration";
        case ContextSegmentKind::kNodeActivation:
            return "activation";
    }
    return "unknown";
}

ContextAddress ContextAddress::root() {
    return ContextAddress({ContextSegment{ContextSegmentKind::kRoot, "root"}});
}

Result<ContextAddress> ContextAddress::from_segments(
    std::vector<ContextSegment> segments) noexcept {
    if (segments.empty() || segments.size() > kMaxDepth) {
        return Result<ContextAddress>::Error(
            invalid_context("ContextAddress must contain between 1 and " +
                            std::to_string(kMaxDepth) + " segments"));
    }
    if (segments.front().kind != ContextSegmentKind::kRoot || segments.front().value != "root") {
        return Result<ContextAddress>::Error(
            invalid_context("ContextAddress must start with the canonical root segment"));
    }
    for (std::size_t index = 0; index < segments.size(); ++index) {
        if (invalid_segment_value(segments[index].value)) {
            return Result<ContextAddress>::Error(invalid_context(
                "ContextAddress segment value is empty, oversized, or contains NUL"));
        }
        if (index != 0 && segments[index].kind == ContextSegmentKind::kRoot) {
            return Result<ContextAddress>::Error(
                invalid_context("ContextAddress cannot contain a nested root segment"));
        }
    }
    return Result<ContextAddress>::Ok(ContextAddress(std::move(segments)));
}

Result<ContextAddress> ContextAddress::child(ContextSegmentKind kind,
                                             std::string value) const noexcept {
    if (kind == ContextSegmentKind::kRoot) {
        return Result<ContextAddress>::Error(
            invalid_context("A child context cannot use the root segment kind"));
    }
    if (invalid_segment_value(value)) {
        return Result<ContextAddress>::Error(
            invalid_context("ContextAddress child value is empty, oversized, or contains NUL"));
    }
    if (segments_.size() >= kMaxDepth) {
        return Result<ContextAddress>::Error(
            invalid_context("ContextAddress exceeds its address-segment budget of " +
                                std::to_string(kMaxDepth)));
    }
    auto next = segments_;
    next.push_back(ContextSegment{kind, std::move(value)});
    return Result<ContextAddress>::Ok(ContextAddress(std::move(next)));
}

std::optional<ContextAddress> ContextAddress::parent() const {
    if (segments_.size() <= 1) return std::nullopt;
    auto parent_segments = segments_;
    parent_segments.pop_back();
    return ContextAddress(std::move(parent_segments));
}

std::string ContextAddress::canonical() const {
    std::string out;
    for (std::size_t index = 0; index < segments_.size(); ++index) {
        if (index != 0) out.push_back('/');
        const auto kind = to_string(segments_[index].kind);
        out.append(kind);
        out.push_back(':');
        out.append(std::to_string(segments_[index].value.size()));
        out.push_back(':');
        out.append(segments_[index].value);
    }
    return out;
}

std::string ContextAddress::digest() const {
    hashing::HashBuilder builder;
    builder.update("openocean.context_address.v1");
    builder.update(canonical());
    return builder.finalize().to_hex();
}

ActivationContext::ActivationContext(RunContext& run_context, ContextAddress address,
                                     ActivationId activation_id, std::string node_id)
    : run_context_(&run_context),
      publish_address_(std::move(address)),
      activation_address_(publish_address_),
      activation_id_(std::move(activation_id)),
      node_id_(std::move(node_id)) {
    auto child = publish_address_.child(ContextSegmentKind::kNodeActivation, node_id_);
    if (child.ok()) {
        activation_address_ = std::move(child).value();
    } else {
        address_status_ = child.status();
    }
}

ActivationContext::~ActivationContext() {
    if (!committed_) rollback();
}

void ActivationContext::put_data(std::string pin_id, std::string schema_id, std::string type_id,
                                 DataPayload payload) {
    const auto key = staged_key(pin_id, schema_id, type_id);
    staged_data_.insert_or_assign(key, StagedData{std::move(pin_id), std::move(schema_id),
                                                  std::move(type_id), std::move(payload)});
}

Status ActivationContext::commit() noexcept try {
    if (committed_) return Status::Ok();
    if (!address_status_.ok()) return address_status_;
    if (rolled_back_ || run_context_ == nullptr || activation_id_.empty() || node_id_.empty()) {
        return Status::Error(
            ErrorCode::kRuntimeError,
            "ActivationContext cannot commit after rollback or with invalid identity",
            "runtime.execution_context", node_id_, {}, {},
            "Create a new activation with non-empty activation and node identifiers.");
    }
    std::map<DataAddress, DataPayload> batch;
    for (auto& [key, value] : staged_data_) {
        static_cast<void>(key);
        batch.emplace(DataAddress{publish_address_,
                                  {contracts::NodeId(node_id_), contracts::PinId(value.pin_id)},
                                  contracts::SchemaId(value.schema_id),
                                  contracts::TypeId(value.type_id)},
                      std::move(value.payload));
    }
    auto published = run_context_->publish_data_batch(std::move(batch), true);
    if (!published.ok()) return published;
    staged_data_.clear();
    committed_ = true;
    return Status::Ok();
} catch (const std::exception& error) {
    return Status::Error(ErrorCode::kInvalidArgument, error.what(), "runtime.activation.commit");
}

void ActivationContext::rollback() noexcept {
    if (committed_) return;
    staged_data_.clear();
    rolled_back_ = true;
}

}  // namespace openocean::runtime
