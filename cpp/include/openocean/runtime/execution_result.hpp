#pragma once
#include <cstddef>
namespace openocean::runtime {
struct ExecutionResult {
    std::size_t total_tasks       = 0;
    std::size_t succeeded         = 0;
    std::size_t failed            = 0;
    std::size_t cancelled         = 0;
    std::size_t paused            = 0;
    std::size_t skipped_by_cache  = 0;
    std::size_t skipped_by_resume = 0;
    std::size_t skipped_by_control = 0;
    std::size_t handled_failures   = 0;
    bool completed_with_recovery  = false;
    bool all_succeeded            = false;  ///< failed==0 && cancelled==0 && succeeded==total
};
}
