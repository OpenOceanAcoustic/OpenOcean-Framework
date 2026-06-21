/// @file registry_snapshot.cpp — PluginOverlay + RegistrySnapshot 实现（M01）。
#include "openocean/core/registry/registry_snapshot.hpp"
#include <algorithm>
#include <set>

namespace openocean { namespace core {

namespace {
bool same_entry(const RegistryEntry& lhs, const RegistryEntry& rhs) noexcept {
    return lhs.name == rhs.name
        && lhs.id == rhs.id
        && lhs.display_name == rhs.display_name
        && lhs.category == rhs.category;
}
}  // namespace

// ===== PluginOverlay =====
Status PluginOverlay::register_entry(RegistryEntry entry) {
    std::unique_lock lock(mutex_);
    auto key = std::string(entry.name);
    if (entries_.find(key) != entries_.end())
        return Status::Error(ErrorCode::kInvalidArgument, std::string("Duplicate entry: ")+std::string(entry.name));
    entries_[key] = entry;
    return Status::Ok();
}
void PluginOverlay::register_or_replace(RegistryEntry entry) {
    std::unique_lock lock(mutex_);
    entries_[std::string(entry.name)] = entry;
}
const RegistryEntry* PluginOverlay::find(std::string_view name) const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(std::string(name));
    return (it != entries_.end()) ? &it->second : nullptr;
}
std::vector<RegistryEntry> PluginOverlay::snapshot(const BuiltinRegistry& builtin) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<RegistryEntry> result;
    // 内置条目优先
    for (auto& e : builtin.all()) result.push_back(e);
    // 插件条目追加（跳过与内置同名的）
    std::set<std::string_view> builtin_names;
    for (auto& e : builtin.all()) builtin_names.insert(e.name);
    for (auto& [k, v] : entries_) if (!builtin_names.count(v.name)) result.push_back(v);
    std::sort(result.begin(), result.end(), [](auto& a, auto& b) { return a.name < b.name; });
    return result;
}
std::size_t PluginOverlay::size() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_); return entries_.size();
}

// ===== RegistrySnapshot =====
RegistrySnapshot RegistrySnapshot::freeze(const BuiltinRegistry& builtin, const PluginOverlay& overlay) {
    RegistrySnapshot snap;
    snap.entries_ = overlay.snapshot(builtin);
    snap.version_ = 1;
    // 构建 name→entry 索引。索引值在 copy/move 后仍然有效，避免缓存元素指针。
    for (std::size_t i = 0; i < snap.entries_.size(); ++i) snap.name_index_[snap.entries_[i].name] = i;
    return snap;
}
const RegistryEntry* RegistrySnapshot::find(std::string_view name) const noexcept {
    auto it = name_index_.find(name);
    return (it != name_index_.end() && it->second < entries_.size()) ? &entries_[it->second] : nullptr;
}
const RegistryEntry* RegistrySnapshot::find_by_id(std::uint32_t id) const noexcept {
    for (auto& e : entries_) if (e.id == id) return &e;
    return nullptr;
}
std::vector<std::string_view> RegistrySnapshot::all_names() const noexcept {
    std::vector<std::string_view> r; for (auto& e : entries_) r.push_back(e.name); return r;
}
bool RegistrySnapshot::operator==(const RegistrySnapshot& rhs) const noexcept {
    if (version_ != rhs.version_ || entries_.size() != rhs.entries_.size()) return false;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (!same_entry(entries_[i], rhs.entries_[i])) return false;
    }
    return true;
}

}} // namespace
