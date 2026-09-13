#pragma once
#include <algorithm>
#include <filesystem>

#include "openocean/process/process_pool.hpp"
namespace openocean::process::detail {
constexpr std::chrono::milliseconds kMaxTimeout{24LL * 60LL * 60LL * 1000LL};

[[nodiscard]] inline Status process_error(ErrorCode code, std::string message,
                                          std::string field_path, std::string suggestion) {
    return Status::Error(code, std::move(message), "process.pool", {}, {}, std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] inline bool contains_nul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

[[nodiscard]] inline bool path_has_parent_ref(const std::filesystem::path& path) {
    return std::any_of(path.begin(), path.end(), [](const auto& part) { return part == ".."; });
}

[[nodiscard]] inline std::filesystem::path normalized_absolute(std::filesystem::path path) {
    std::error_code ec;
    auto absolute = path.is_absolute() ? std::move(path) : std::filesystem::absolute(path, ec);
    if (ec) return {};
    return absolute.lexically_normal();
}

[[nodiscard]] inline bool path_inside_root(const std::filesystem::path& candidate,
                                           const std::filesystem::path& root) {
    const auto normalized_candidate = normalized_absolute(candidate);
    const auto normalized_root = normalized_absolute(root);
    if (normalized_candidate.empty() || normalized_root.empty()) return false;
    auto cand_it = normalized_candidate.begin();
    auto root_it = normalized_root.begin();
    for (; root_it != normalized_root.end(); ++root_it, ++cand_it) {
        if (cand_it == normalized_candidate.end() || *cand_it != *root_it) return false;
    }
    return true;
}

[[nodiscard]] inline bool supported_process_protocol(std::string_view protocol) noexcept {
    return protocol == kProcessWorkerProtocol || protocol == kProcessWorkerProtocolV2 ||
           protocol == kProcessWorkerProtocolV3 || protocol == kProcessWorkerProtocolV4;
}

}  // namespace openocean::process::detail
