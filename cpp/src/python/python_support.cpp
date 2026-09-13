#include "python_support.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "openocean/python/python_worker.hpp"
namespace openocean::python {
namespace detail {
[[nodiscard]] std::string owned(std::string_view value) {
    std::string out;
    out.assign(value.data(), value.size());
    return out;
}

[[nodiscard]] Status python_error(ErrorCode code, std::string message, std::string field_path,
                                  std::string suggestion) {
    return Status::Error(code, std::move(message), "python", {}, {}, std::move(field_path),
                         std::move(suggestion));
}

[[nodiscard]] bool contains_nul(std::string_view text) noexcept {
    return text.find('\0') != std::string_view::npos;
}

[[nodiscard]] bool parse_json_payload(const DataPayload& payload) {
    const auto text = std::string(payload.begin(), payload.end());
    const auto parsed = nlohmann::json::parse(text, nullptr, false);
    return !parsed.is_discarded();
}

[[nodiscard]] bool path_has_parent_ref(const std::filesystem::path& path) {
    return std::any_of(path.begin(), path.end(),
                       [](const std::filesystem::path& part) { return part == ".."; });
}

[[nodiscard]] bool path_has_nul(const std::filesystem::path& path) {
    return contains_nul(path.string());
}

[[nodiscard]] std::filesystem::path normalized_absolute(std::filesystem::path path) {
    std::error_code ec;
    auto absolute = path.is_absolute() ? std::move(path) : std::filesystem::absolute(path, ec);
    if (ec) return {};
    return absolute.lexically_normal();
}

[[nodiscard]] bool path_inside_root(const std::filesystem::path& candidate,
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

[[nodiscard]] std::string payload_to_string(const DataPayload& payload) {
    return std::string(payload.begin(), payload.end());
}

[[nodiscard]] DataPayload string_to_payload(std::string_view text) {
    return DataPayload(text.begin(), text.end());
}

}  // namespace detail
using namespace detail;

}  // namespace openocean::python
