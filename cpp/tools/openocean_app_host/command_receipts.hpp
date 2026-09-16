#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>
namespace openocean::app_host {
enum class ReceiptPolicy { kNone, kVolatile, kDurable };
[[nodiscard]] std::string_view to_string(ReceiptPolicy policy) noexcept;

// Durable request facts, independent of transport delivery. A claimed identity
// is never executed again, including after an incomplete/crashed publication.
class CommandReceipts {
public:
    using Json = nlohmann::ordered_json;
    explicit CommandReceipts(std::filesystem::path root) : root_(std::move(root)) {}
    [[nodiscard]] static ReceiptPolicy policy(std::string_view command);
    [[nodiscard]] static bool required(std::string_view command);
    [[nodiscard]] std::optional<Json> claim(const Json& request, std::uint64_t generation);
    void executing(const std::string& id);
    void finish(const std::string& id, const Json& response, bool rejected);
    [[nodiscard]] Json query(const std::string& id) const;
    [[nodiscard]] Json result(const std::string& id) const;

private:
    std::filesystem::path root_;
    [[nodiscard]] std::filesystem::path directory(const std::string& id) const;
    void store(const std::filesystem::path& path, const Json& value) const;
};
}  // namespace openocean::app_host
