#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
namespace openocean::app::engine {
enum class RunFaultKind : std::size_t { kJournal, kHistory, kCleanup, kUnexpected, kWorkerJoin };
struct RunFaultRecord {
    RunFaultKind kind;
    const char* resource;
    const char* recovery_condition;
    bool storage_scope;
    bool active = false;
};
// Preallocated with its owner: even emergency failure can retain ownership
// without allocating a global diagnostic/map entry from a noexcept boundary.
struct RunFaults {
    std::array<RunFaultRecord, 5> records{
        {{RunFaultKind::kJournal, "event_journal",
          "Validate every sequence and retry the original journal commit", true},
         {RunFaultKind::kHistory, "run_history",
          "Republish the original terminal record after storage becomes writable", true},
         {RunFaultKind::kCleanup, "managed_resources",
          "Retry owned cleanup and verify all owner resource counts are zero", false},
         {RunFaultKind::kUnexpected, "run_owner",
          "Verify owned cleanup and complete durable failure history", false},
         {RunFaultKind::kWorkerJoin, "worker_thread",
          "Retry joining the retained worker before releasing its owner", false}}};
    std::uint32_t attempts = 0;
    std::chrono::steady_clock::time_point retry_after{};
    void set(RunFaultKind kind) noexcept {
        if (!any()) retry_after = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        records[static_cast<std::size_t>(kind)].active = true;
    }
    void set(RunFaultKind kind, bool storage_scope) noexcept {
        set(kind);
        records[static_cast<std::size_t>(kind)].storage_scope = storage_scope;
    }
    void clear(RunFaultKind kind) noexcept {
        records[static_cast<std::size_t>(kind)].active = false;
    }
    [[nodiscard]] bool any() const noexcept {
        for (const auto& record : records)
            if (record.active) return true;
        return false;
    }
    [[nodiscard]] bool blocks_storage() const noexcept {
        for (const auto& record : records)
            if (record.active && record.storage_scope) return true;
        return false;
    }
};
}  // namespace openocean::app::engine
