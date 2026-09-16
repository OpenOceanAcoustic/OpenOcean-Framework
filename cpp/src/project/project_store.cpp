#include "openocean/project/project_store.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <system_error>
#include <utility>

#include "openocean/resource/atomic_file_writer.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace openocean::project {

namespace fs = std::filesystem;

namespace {

[[nodiscard]] Status store_error(ErrorCode code, std::string message, std::string field = {}) {
    return Status::Error(code, std::move(message), "project.store", {}, {}, std::move(field),
                         "Keep every project asset inside its declared project root.");
}

[[nodiscard]] bool valid_project_name(std::string_view value) noexcept {
    if (value.empty() || value.size() > 128 || value.find('\0') != std::string_view::npos)
        return false;
    return std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return std::isalnum(ch) != 0 || ch == '-' || ch == '_';
    });
}

[[nodiscard]] Result<std::string> read_text(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream.is_open())
        return Result<std::string>::Error(
            store_error(ErrorCode::kFileNotFound, "Unable to open project file: " + path.string(),
                        path.generic_string()));
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    if (!stream.good() && !stream.eof())
        return Result<std::string>::Error(
            store_error(ErrorCode::kIoError, "Unable to read project file: " + path.string(),
                        path.generic_string()));
    return Result<std::string>::Ok(buffer.str());
}

[[nodiscard]] Status atomic_write(const fs::path& path, std::string_view data) {
    resource::AtomicFileWriter writer(path.string());
    auto status = writer.open();
    if (!status.ok()) return status;
    status = writer.write(data.data(), data.size());
    if (!status.ok()) return status;
    return writer.commit();
}

[[nodiscard]] bool has_symlink_component(const fs::path& root, const fs::path& relative) {
    std::error_code ec;
    fs::path current = root;
    for (const auto& component : relative) {
        current /= component;
        const auto state = fs::symlink_status(current, ec);
        if (ec) {
            ec.clear();
            continue;
        }
        if (fs::is_symlink(state)) return true;
    }
    return false;
}

[[nodiscard]] Result<fs::path> resolve_asset_path(const fs::path& root, const fs::path& relative) {
    const auto text = relative.generic_string();
    if (text.empty() || text.find('\0') != std::string::npos || relative.is_absolute() ||
        relative.has_root_name() || relative.has_root_directory()) {
        return Result<fs::path>::Error(store_error(
            ErrorCode::kInvalidArgument, "Asset path must be project-relative", "relative_path"));
    }
    const auto normalized = relative.lexically_normal();
    if (normalized.generic_string() != text)
        return Result<fs::path>::Error(store_error(
            ErrorCode::kInvalidArgument, "Asset path must already be normalized", "relative_path"));
    auto component = normalized.begin();
    if (component == normalized.end() || component->generic_string() != "Assets")
        return Result<fs::path>::Error(store_error(ErrorCode::kPermissionDenied,
                                                   "Asset path is outside Assets/Blueprints",
                                                   "relative_path"));
    ++component;
    if (component == normalized.end() || component->generic_string() != "Blueprints")
        return Result<fs::path>::Error(store_error(ErrorCode::kPermissionDenied,
                                                   "Asset path is outside Assets/Blueprints",
                                                   "relative_path"));
    for (const auto& part : normalized) {
        if (part == "." || part == "..")
            return Result<fs::path>::Error(store_error(ErrorCode::kPermissionDenied,
                                                       "Asset path traversal is forbidden",
                                                       "relative_path"));
    }
    if (has_symlink_component(root, normalized))
        return Result<fs::path>::Error(store_error(
            ErrorCode::kPermissionDenied, "Asset path crosses a symbolic link", "relative_path"));
    return Result<fs::path>::Ok((root / normalized).lexically_normal());
}

[[nodiscard]] Result<fs::path> find_manifest(const fs::path& root) {
    std::error_code ec;
    if (!fs::is_directory(root, ec))
        return Result<fs::path>::Error(
            store_error(ErrorCode::kFileNotFound, "Project root does not exist", "root"));
    std::vector<fs::path> manifests;
    for (fs::directory_iterator iterator(root, ec), end; !ec && iterator != end;
         iterator.increment(ec)) {
        const auto& entry = *iterator;
        if (entry.is_regular_file(ec) &&
            entry.path().filename().string().ends_with(".ooproject.json"))
            manifests.push_back(entry.path());
    }
    if (ec || manifests.size() != 1)
        return Result<fs::path>::Error(store_error(
            ErrorCode::kSchemaViolation,
            "Project root must contain exactly one .ooproject.json manifest", "manifest"));
    return Result<fs::path>::Ok(std::move(manifests.front()));
}

[[nodiscard]] AssetRegistryEntry registry_entry(const BlueprintAsset& asset,
                                                const fs::path& relative_path) {
    AssetRegistryEntry entry;
    entry.asset_id = asset.asset_id;
    entry.relative_path = relative_path.generic_string();
    entry.asset_type = asset.asset_type;
    entry.document_digest = asset.document.content_digest;
    entry.revision = asset.document.revision;
    for (const auto& dependency : asset.dependencies)
        entry.dependencies.push_back(dependency.asset_id);
    return entry;
}

}  // namespace

struct ProjectStore::Impl {
    fs::path root;
    BlueprintProjectManifest manifest;
    AssetRegistry registry;
    ProjectOpenMode mode = ProjectOpenMode::kReadOnly;
#ifdef _WIN32
    HANDLE lock_handle = INVALID_HANDLE_VALUE;
#else
    int lock_fd = -1;
#endif

    ~Impl() {
#ifdef _WIN32
        if (lock_handle != INVALID_HANDLE_VALUE) CloseHandle(lock_handle);
#else
        if (lock_fd >= 0) {
            flock(lock_fd, LOCK_UN);
            close(lock_fd);
        }
#endif
    }
};

namespace {

template <typename ImplType>
[[nodiscard]] Status acquire_writer_lock(ImplType& impl) {
    const auto lock_path = impl.root / ".openocean/project.lock";
#ifdef _WIN32
    impl.lock_handle = CreateFileW(lock_path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                   OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (impl.lock_handle == INVALID_HANDLE_VALUE)
        return store_error(ErrorCode::kPermissionDenied, "Project is already open for writing",
                           "project.lock");
    char host_buffer[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD host_size = static_cast<DWORD>(sizeof(host_buffer));
    const std::string host = GetComputerNameA(host_buffer, &host_size)
                                 ? std::string(host_buffer, host_size)
                                 : std::string("unknown");
    const auto started = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    const std::string metadata = "pid=" + std::to_string(GetCurrentProcessId()) + "\nhost=" + host +
                                 "\nstarted_utc=" + std::to_string(started) + "\n";
    SetFilePointer(impl.lock_handle, 0, nullptr, FILE_BEGIN);
    SetEndOfFile(impl.lock_handle);
    DWORD written = 0;
    if (!WriteFile(impl.lock_handle, metadata.data(), static_cast<DWORD>(metadata.size()), &written,
                   nullptr) ||
        written != metadata.size() || !FlushFileBuffers(impl.lock_handle)) {
        CloseHandle(impl.lock_handle);
        impl.lock_handle = INVALID_HANDLE_VALUE;
        return store_error(ErrorCode::kIoError, "Unable to persist project lock metadata",
                           "project.lock");
    }
#else
    impl.lock_fd = ::open(lock_path.c_str(), O_CREAT | O_RDWR, 0600);
    if (impl.lock_fd < 0 || flock(impl.lock_fd, LOCK_EX | LOCK_NB) != 0) {
        if (impl.lock_fd >= 0) close(impl.lock_fd);
        impl.lock_fd = -1;
        return store_error(ErrorCode::kPermissionDenied, "Project is already open for writing",
                           "project.lock");
    }
    char host_buffer[256] = {};
    const std::string host = gethostname(host_buffer, sizeof(host_buffer)) == 0
                                 ? std::string(host_buffer)
                                 : std::string("unknown");
    const auto started = std::chrono::duration_cast<std::chrono::seconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
    const std::string metadata = "pid=" + std::to_string(getpid()) + "\nhost=" + host +
                                 "\nstarted_utc=" + std::to_string(started) + "\n";
    if (ftruncate(impl.lock_fd, 0) != 0 ||
        write(impl.lock_fd, metadata.data(), metadata.size()) !=
            static_cast<ssize_t>(metadata.size()) ||
        fsync(impl.lock_fd) != 0)
        return store_error(ErrorCode::kIoError, "Unable to persist project lock metadata",
                           "project.lock");
#endif
    return Status::Ok();
}

template <typename ImplType>
[[nodiscard]] Status save_registry(const ImplType& impl, const AssetRegistry& registry) {
    return atomic_write(impl.root / impl.manifest.registry_path, registry.to_json());
}

}  // namespace

ProjectStore::ProjectStore(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
ProjectStore::~ProjectStore() = default;
ProjectStore::ProjectStore(ProjectStore&&) noexcept = default;
ProjectStore& ProjectStore::operator=(ProjectStore&&) noexcept = default;

Result<ProjectStore> ProjectStore::create(const ProjectCreateOptions& options) {
    if (!valid_project_name(options.name))
        return Result<ProjectStore>::Error(
            store_error(ErrorCode::kInvalidArgument,
                        "Project name may only contain letters, digits, '-' and '_'", "name"));
    std::error_code ec;
    if (fs::exists(options.root, ec) && !fs::is_empty(options.root, ec))
        return Result<ProjectStore>::Error(store_error(
            ErrorCode::kSchemaViolation, "Project root must be absent or empty", "root"));
    fs::create_directories(options.root / "Assets/Blueprints", ec);
    if (ec)
        return Result<ProjectStore>::Error(
            store_error(ErrorCode::kIoError, "Unable to create project asset directories", "root"));
    for (const auto* directory : {"journal", "checkpoints", "autosave", "trash"}) {
        fs::create_directories(options.root / ".openocean" / directory, ec);
        if (ec)
            return Result<ProjectStore>::Error(
                store_error(ErrorCode::kIoError,
                            "Unable to create project infrastructure directories", "root"));
    }
    auto canonical_root = fs::weakly_canonical(options.root, ec);
    if (ec)
        return Result<ProjectStore>::Error(
            store_error(ErrorCode::kIoError, "Unable to resolve project root", "root"));

    auto impl = std::make_unique<Impl>();
    impl->root = std::move(canonical_root);
    impl->mode = ProjectOpenMode::kReadWrite;
    auto status = acquire_writer_lock(*impl);
    if (!status.ok()) return Result<ProjectStore>::Error(std::move(status));

    auto project_id =
        options.asset_id_generator ? options.asset_id_generator() : AssetId::generate();
    if (project_id.is_error()) return Result<ProjectStore>::Error(project_id.status());
    impl->manifest.project_id = std::move(project_id).value();
    impl->manifest.name = options.name;
    status = impl->manifest.validate();
    if (!status.ok()) return Result<ProjectStore>::Error(std::move(status));
    status =
        atomic_write(impl->root / (options.name + ".ooproject.json"), impl->manifest.to_json());
    if (!status.ok()) return Result<ProjectStore>::Error(std::move(status));
    status = save_registry(*impl, impl->registry);
    if (!status.ok()) return Result<ProjectStore>::Error(std::move(status));
    return Result<ProjectStore>::Ok(ProjectStore(std::move(impl)));
}

Result<ProjectStore> ProjectStore::open(const fs::path& root, ProjectOpenMode mode) {
    return open_for_workspace(root, mode, true);
}

Result<ProjectStore> ProjectStore::open_for_workspace(const fs::path& root, ProjectOpenMode mode,
                                                      bool validate_assets) {
    std::error_code ec;
    auto canonical_root = fs::weakly_canonical(root, ec);
    if (ec)
        return Result<ProjectStore>::Error(
            store_error(ErrorCode::kFileNotFound, "Project root does not exist", "root"));
    auto manifest_path = find_manifest(canonical_root);
    if (manifest_path.is_error()) return Result<ProjectStore>::Error(manifest_path.status());
    auto manifest_text = read_text(manifest_path.value());
    if (manifest_text.is_error()) return Result<ProjectStore>::Error(manifest_text.status());
    auto manifest = BlueprintProjectManifest::from_json(manifest_text.value());
    if (manifest.is_error()) return Result<ProjectStore>::Error(manifest.status());

    auto impl = std::make_unique<Impl>();
    impl->root = std::move(canonical_root);
    impl->manifest = std::move(manifest).value();
    impl->mode = mode;
    if (mode == ProjectOpenMode::kReadWrite) {
        auto status = acquire_writer_lock(*impl);
        if (!status.ok()) return Result<ProjectStore>::Error(std::move(status));
    }
    auto registry_text = read_text(impl->root / impl->manifest.registry_path);
    if (registry_text.is_error()) return Result<ProjectStore>::Error(registry_text.status());
    auto registry = AssetRegistry::from_json(registry_text.value());
    if (registry.is_error()) return Result<ProjectStore>::Error(registry.status());
    impl->registry = std::move(registry).value();
    for (const auto& [asset_id, entry] : impl->registry.entries()) {
        if (entry.deleted) continue;
        auto path = resolve_asset_path(impl->root, entry.relative_path);
        if (path.is_error()) return Result<ProjectStore>::Error(path.status());
        if (!validate_assets) continue;  // Workspace validates checkpoint or canonical assets once.
        auto asset = read_asset_file(path.value());
        if (asset.is_error()) return Result<ProjectStore>::Error(asset.status());
        const bool digest_matches =
            asset.value().document.content_digest == entry.document_digest ||
            asset.value().source_document_digest == entry.document_digest;
        if (asset.value().asset_id != asset_id || !digest_matches)
            return Result<ProjectStore>::Error(
                store_error(ErrorCode::kCacheCorrupt,
                            "Registry does not match the referenced asset", entry.relative_path));
    }
    return Result<ProjectStore>::Ok(ProjectStore(std::move(impl)));
}

Result<BlueprintAsset> ProjectStore::read_asset_file(const fs::path& path) {
    auto text = read_text(path);
    if (text.is_error()) return Result<BlueprintAsset>::Error(text.status());
    return BlueprintAsset::from_json(text.value());
}

Status ProjectStore::enable_checkpoint_storage() {
    if (impl_->mode != ProjectOpenMode::kReadWrite)
        return Status::Error(ErrorCode::kPermissionDenied,
                             "storage upgrade requires project writer lock");
    if (impl_->manifest.format_version == 2) return Status::Ok();
    auto path = find_manifest(impl_->root);
    if (!path.ok()) return path.status();
    auto backup = path.value();
    backup += ".v1.backup";
    std::error_code ec;
    if (!fs::exists(backup, ec)) {
        auto status = atomic_write(backup, impl_->manifest.to_json());
        if (!status.ok()) return status;
    }
    auto upgraded = impl_->manifest;
    upgraded.format_version = 2;
    auto status = atomic_write(path.value(), upgraded.to_json());
    if (status.ok()) impl_->manifest = std::move(upgraded);
    return status;
}

ProjectOpenMode ProjectStore::mode() const noexcept { return impl_->mode; }
const fs::path& ProjectStore::root() const noexcept { return impl_->root; }
const BlueprintProjectManifest& ProjectStore::manifest() const noexcept { return impl_->manifest; }
const AssetRegistry& ProjectStore::registry() const noexcept { return impl_->registry; }

Status ProjectStore::write_asset(const BlueprintAsset& asset, const fs::path& relative_path) {
    if (impl_->mode != ProjectOpenMode::kReadWrite)
        return store_error(ErrorCode::kPermissionDenied, "Read-only project cannot write assets",
                           "mode");
    auto status = asset.validate();
    if (!status.ok()) return status;
    auto target = resolve_asset_path(impl_->root, relative_path);
    if (target.is_error()) return target.status();
    if (target.value().extension() != ".json" ||
        !target.value().filename().string().ends_with(".oobp.json"))
        return store_error(ErrorCode::kInvalidArgument,
                           "Blueprint asset filename must end with .oobp.json", "relative_path");
    if (const auto* existing = impl_->registry.find(asset.asset_id);
        existing != nullptr && existing->relative_path != relative_path.generic_string()) {
        return store_error(ErrorCode::kSchemaViolation,
                           "write_asset cannot change an existing AssetId path", "relative_path");
    }

    AssetRegistry candidate = impl_->registry;
    status = candidate.upsert(registry_entry(asset, relative_path));
    if (!status.ok()) return status;
    status = candidate.validate();
    if (!status.ok()) return status;
    status = atomic_write(target.value(), asset.to_json());
    if (!status.ok()) return status;
    status = save_registry(*impl_, candidate);
    if (!status.ok()) return status;
    impl_->registry = std::move(candidate);
    return Status::Ok();
}

Status ProjectStore::rename_asset(const AssetId& asset_id, const fs::path& relative_path) {
    if (impl_->mode != ProjectOpenMode::kReadWrite) {
        return store_error(ErrorCode::kPermissionDenied, "Read-only project cannot rename assets",
                           "mode");
    }
    const auto* existing = impl_->registry.find(asset_id);
    if (existing == nullptr || existing->deleted) {
        return store_error(ErrorCode::kFileNotFound, "Only active registered assets can be renamed",
                           "asset_id");
    }
    auto source = resolve_asset_path(impl_->root, existing->relative_path);
    if (source.is_error()) return source.status();
    auto target = resolve_asset_path(impl_->root, relative_path);
    if (target.is_error()) return target.status();
    if (!target.value().filename().string().ends_with(".oobp.json")) {
        return store_error(ErrorCode::kInvalidArgument,
                           "Blueprint asset filename must end with .oobp.json", "relative_path");
    }
    std::error_code ec;
    if (fs::exists(target.value(), ec)) {
        return store_error(ErrorCode::kSchemaViolation, "Rename target already exists",
                           "relative_path");
    }
    fs::create_directories(target.value().parent_path(), ec);
    if (ec)
        return store_error(ErrorCode::kIoError, "Unable to create rename target directory",
                           "relative_path");
    auto candidate = impl_->registry;
    auto updated = *existing;
    updated.relative_path = relative_path.generic_string();
    auto status = candidate.upsert(std::move(updated));
    if (!status.ok()) return status;
    status = candidate.validate();
    if (!status.ok()) return status;
    fs::rename(source.value(), target.value(), ec);
    if (ec)
        return store_error(ErrorCode::kIoError, "Unable to atomically rename Blueprint asset",
                           "relative_path");
    status = save_registry(*impl_, candidate);
    if (!status.ok()) {
        std::error_code rollback_ec;
        fs::rename(target.value(), source.value(), rollback_ec);
        return status;
    }
    impl_->registry = std::move(candidate);
    return Status::Ok();
}

Status ProjectStore::trash_asset(const AssetId& asset_id) {
    if (impl_->mode != ProjectOpenMode::kReadWrite) {
        return store_error(ErrorCode::kPermissionDenied, "Read-only project cannot delete assets",
                           "mode");
    }
    const auto* existing = impl_->registry.find(asset_id);
    if (existing == nullptr || existing->deleted) {
        return store_error(ErrorCode::kFileNotFound, "Only active registered assets can be deleted",
                           "asset_id");
    }
    if (!impl_->registry.dependents_of(asset_id).empty()) {
        return store_error(ErrorCode::kMissingDependency,
                           "Asset is still referenced by active assets", "asset_id");
    }
    auto source = resolve_asset_path(impl_->root, existing->relative_path);
    if (source.is_error()) return source.status();
    const auto trash_root = impl_->root / ".openocean/trash" / asset_id.value();
    const auto target = trash_root / source.value().filename();
    std::error_code ec;
    fs::create_directories(trash_root, ec);
    if (ec || fs::exists(target, ec)) {
        return store_error(ErrorCode::kIoError, "Unable to create unique project trash entry",
                           "trash");
    }
    auto candidate = impl_->registry;
    auto updated = *existing;
    updated.deleted = true;
    auto status = candidate.upsert(std::move(updated));
    if (!status.ok()) return status;
    status = candidate.validate();
    if (!status.ok()) return status;
    fs::rename(source.value(), target, ec);
    if (ec)
        return store_error(ErrorCode::kIoError, "Unable to move asset into project trash", "trash");
    status = save_registry(*impl_, candidate);
    if (!status.ok()) {
        std::error_code rollback_ec;
        fs::rename(target, source.value(), rollback_ec);
        return status;
    }
    impl_->registry = std::move(candidate);
    return Status::Ok();
}

Status ProjectStore::restore_asset(const AssetId& asset_id) {
    if (impl_->mode != ProjectOpenMode::kReadWrite) {
        return store_error(ErrorCode::kPermissionDenied, "Read-only project cannot restore assets",
                           "mode");
    }
    const auto* existing = impl_->registry.find(asset_id);
    if (existing == nullptr || !existing->deleted) {
        return store_error(ErrorCode::kInvalidArgument, "Only deleted assets can be restored",
                           "asset_id");
    }
    auto target = resolve_asset_path(impl_->root, existing->relative_path);
    if (target.is_error()) return target.status();
    const auto source =
        impl_->root / ".openocean/trash" / asset_id.value() / target.value().filename();
    std::error_code ec;
    if (!fs::is_regular_file(source, ec) || fs::exists(target.value(), ec)) {
        return store_error(ErrorCode::kCacheCorrupt,
                           "Project trash entry is missing or restore target is occupied", "trash");
    }
    fs::create_directories(target.value().parent_path(), ec);
    if (ec)
        return store_error(ErrorCode::kIoError, "Unable to create restore target directory",
                           "relative_path");
    auto candidate = impl_->registry;
    auto updated = *existing;
    updated.deleted = false;
    auto status = candidate.upsert(std::move(updated));
    if (!status.ok()) return status;
    status = candidate.validate();
    if (!status.ok()) return status;
    fs::rename(source, target.value(), ec);
    if (ec)
        return store_error(ErrorCode::kIoError, "Unable to restore asset from project trash",
                           "trash");
    status = save_registry(*impl_, candidate);
    if (!status.ok()) {
        std::error_code rollback_ec;
        fs::rename(target.value(), source, rollback_ec);
        return status;
    }
    fs::remove(source.parent_path(), ec);
    impl_->registry = std::move(candidate);
    return Status::Ok();
}

Result<BlueprintAsset> ProjectStore::load_asset(const AssetId& asset_id) const {
    const auto* entry = impl_->registry.find(asset_id);
    if (entry == nullptr || entry->deleted)
        return Result<BlueprintAsset>::Error(
            store_error(ErrorCode::kFileNotFound, "Asset is not registered", "asset_id"));
    auto path = resolve_asset_path(impl_->root, entry->relative_path);
    if (path.is_error()) return Result<BlueprintAsset>::Error(path.status());
    auto asset = read_asset_file(path.value());
    if (asset.is_error()) return asset;
    const bool digest_matches = asset.value().document.content_digest == entry->document_digest ||
                                asset.value().source_document_digest == entry->document_digest;
    if (asset.value().asset_id != asset_id || !digest_matches)
        return Result<BlueprintAsset>::Error(store_error(
            ErrorCode::kCacheCorrupt, "Asset content differs from registry", entry->relative_path));
    return asset;
}

Status ProjectStore::rebuild_registry() {
    if (impl_->mode != ProjectOpenMode::kReadWrite)
        return store_error(ErrorCode::kPermissionDenied,
                           "Read-only project cannot rebuild registry", "mode");
    AssetRegistry candidate;
    std::error_code ec;
    const auto asset_root = impl_->root / impl_->manifest.asset_root;
    for (fs::recursive_directory_iterator iterator(asset_root, fs::directory_options::none, ec),
         end;
         !ec && iterator != end; iterator.increment(ec)) {
        const auto& item = *iterator;
        const auto state = item.symlink_status(ec);
        if (ec) break;
        if (fs::is_symlink(state))
            return store_error(ErrorCode::kPermissionDenied,
                               "Registry rebuild refuses symbolic links",
                               item.path().generic_string());
        if (!item.is_regular_file(ec) || !item.path().filename().string().ends_with(".oobp.json"))
            continue;
        auto asset = read_asset_file(item.path());
        if (asset.is_error()) return asset.status();
        auto relative = fs::relative(item.path(), impl_->root, ec);
        if (ec)
            return store_error(ErrorCode::kIoError, "Unable to derive project-relative asset path",
                               item.path().generic_string());
        auto status = candidate.insert(registry_entry(asset.value(), relative));
        if (!status.ok()) return status;
    }
    if (ec)
        return store_error(ErrorCode::kIoError, "Unable to scan project assets",
                           asset_root.generic_string());
    auto status = candidate.validate();
    if (!status.ok()) return status;
    status = save_registry(*impl_, candidate);
    if (!status.ok()) return status;
    impl_->registry = std::move(candidate);
    return Status::Ok();
}

}  // namespace openocean::project
