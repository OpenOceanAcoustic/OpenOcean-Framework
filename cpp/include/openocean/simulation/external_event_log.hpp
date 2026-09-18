#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "openocean/simulation/scheduler.hpp"

namespace openocean::simulation {

inline constexpr std::string_view kExternalEventLogContract = "openocean.external_event_log";
inline constexpr std::uint32_t kExternalEventLogVersion = 1;

struct ExternalEventRecord {
    std::uint64_t index = 0;
    SimulationEvent event;
    std::string previous_digest;
    std::string record_digest;
};

struct ExternalEventLog {
    std::vector<ExternalEventRecord> records;
    std::string content_digest;
};

class ExternalEventLogWriter {
public:
    explicit ExternalEventLogWriter(std::filesystem::path path,
                                    std::size_t max_bytes = 64 * 1024 * 1024);

    [[nodiscard]] Status append(const SimulationEvent& admitted_event);
    [[nodiscard]] const ExternalEventLog& log() const noexcept { return log_; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
    std::size_t max_bytes_;
    ExternalEventLog log_;
};

[[nodiscard]] Result<ExternalEventLog> read_external_event_log(const std::filesystem::path& path,
                                                               std::size_t max_bytes = 64 * 1024 *
                                                                                       1024);

}  // namespace openocean::simulation
