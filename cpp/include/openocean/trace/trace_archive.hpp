#pragma once
#include <memory>

#include "openocean/trace/trace_recorder.hpp"
namespace openocean::trace {
// A bounded decoded/indexed view. A cold query verifies complete bytes, while a
// hot query checks only the immutable publication identity. Source remains authoritative.
class TraceArchive {
public:
    explicit TraceArchive(std::size_t max_bytes = 64U * 1024U * 1024U);
    ~TraceArchive();
    Result<TraceEventPage> query(const std::filesystem::path& path,
                                 std::string_view expected_digest,
                                 const TraceEventQuery& query) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace openocean::trace
