/*
 * Mosaic — persistent per-application guest container.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: versioned guest home/data layout and host-path translation.
 * Changelog:
 * - 2026-08-28: initial persistent container model for isolated application data.
 */
#include <mosaic/process/ApplicationContainer.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>
#include <utility>

namespace mosaic::process {
namespace {

namespace fs = std::filesystem;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

std::string normalizedAbsolute(const fs::path& path) {
    return fs::absolute(path).lexically_normal().string();
}

bool componentPrefix(std::string_view path, std::string_view root) noexcept {
    if (path == root) return true;
    if (root.empty() || path.size() <= root.size()) return false;
    if (path.compare(0, root.size(), root) != 0) return false;
    return root.back() == '/' || path[root.size()] == '/';
}

core::Status createDirectory(const std::string& path) {
    std::error_code error;
    fs::create_directories(fs::path(path), error);
    if (error) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "failed to create application container directory");
    }

    const auto status = fs::symlink_status(fs::path(path), error);
    if (error || !fs::is_directory(status) || fs::is_symlink(status)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "application container directory is not a real directory");
    }
    return core::Status::ok();
}

}  // namespace

bool ApplicationContainer::validAppKey(std::string_view appKey) noexcept {
    if (appKey.empty() || appKey.size() > 160) return false;
    return std::all_of(appKey.begin(), appKey.end(), [](unsigned char character) {
        return std::isalnum(character) != 0 || character == '.' || character == '-' ||
               character == '_';
    });
}

bool ApplicationContainer::guestPathHasUnsafeComponent(std::string_view path) noexcept {
    size_t offset = 0;
    while (offset <= path.size()) {
        const size_t end = path.find('/', offset);
        const size_t length = (end == std::string_view::npos ? path.size() : end) - offset;
        const auto component = path.substr(offset, length);
        if (component == "..") return true;
        if (end == std::string_view::npos) break;
        offset = end + 1;
    }
    return false;
}

bool ApplicationContainer::pathWithin(std::string_view path, std::string_view root) noexcept {
    return componentPrefix(path, root);
}

core::Status ApplicationContainer::open(ApplicationContainerConfig config,
                                         ApplicationContainer& out) {
    if (!validAppKey(config.appKey)) {
        return invalid("application container key contains unsupported characters");
    }
    if (config.schemaVersion == 0 || config.schemaVersion > 9999) {
        return invalid("application container schema version is invalid");
    }
    if (config.guestHome.empty() || config.guestHome.front() != '/' ||
        guestPathHasUnsafeComponent(config.guestHome)) {
        return invalid("guest home must be a safe absolute path");
    }

    fs::path storage(config.storageRoot);
    if (!storage.is_absolute()) {
        return invalid("application container storage root must be absolute");
    }

    config.storageRoot = normalizedAbsolute(storage);
    config.guestHome = fs::path(config.guestHome).lexically_normal().string();

    const fs::path appRoot = fs::path(config.storageRoot) / config.appKey /
                             ("v" + std::to_string(config.schemaVersion));
    const fs::path home = appRoot / "Data";

    ApplicationContainer candidate;
    candidate.config_ = std::move(config);
    candidate.layout_.root = appRoot.lexically_normal().string();
    candidate.layout_.home = home.string();
    candidate.layout_.desktop = (home / "Desktop").string();
    candidate.layout_.documents = (home / "Documents").string();
    candidate.layout_.downloads = (home / "Downloads").string();
    candidate.layout_.library = (home / "Library").string();
    candidate.layout_.applicationSupport = (home / "Library" / "Application Support").string();
    candidate.layout_.preferences = (home / "Library" / "Preferences").string();
    candidate.layout_.caches = (appRoot / "Cache").string();
    candidate.layout_.temporary = (appRoot / "Temporary").string();
    candidate.layout_.state = (appRoot / "State").string();
    candidate.layout_.snapshots = (appRoot / "Snapshots").string();

    const std::string* directories[] = {
        &candidate.layout_.root,
        &candidate.layout_.home,
        &candidate.layout_.desktop,
        &candidate.layout_.documents,
        &candidate.layout_.downloads,
        &candidate.layout_.library,
        &candidate.layout_.applicationSupport,
        &candidate.layout_.preferences,
        &candidate.layout_.caches,
        &candidate.layout_.temporary,
        &candidate.layout_.state,
        &candidate.layout_.snapshots,
    };
    for (const auto* directory : directories) {
        const auto status = createDirectory(*directory);
        if (!status) return status;
    }

    std::error_code error;
    const fs::path canonicalStorage = fs::weakly_canonical(candidate.config_.storageRoot, error);
    if (error) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "failed to canonicalize application container storage root");
    }
    const fs::path canonicalContainer = fs::weakly_canonical(candidate.layout_.root, error);
    if (error || !componentPrefix(canonicalContainer.string(), canonicalStorage.string())) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "application container escaped the configured storage root");
    }

    out = std::move(candidate);
    return core::Status::ok();
}

core::Status ApplicationContainer::translateGuestPath(std::string_view guestPath,
                                                       std::string& hostPath) const {
    if (layout_.root.empty()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "application container is not initialized");
    }
    if (guestPath.empty() || guestPathHasUnsafeComponent(guestPath)) {
        return invalid("guest path is empty or contains parent traversal");
    }

    std::string_view suffix;
    const std::string& guestHome = config_.guestHome;
    const std::string_view homeView(guestHome);
    const std::string_view tmpView("/tmp");
    const std::string* base = nullptr;
    const std::string guestCaches = guestHome + "/Library/Caches";
    const std::string_view cachesView(guestCaches);

    if (guestPath == cachesView) {
        base = &layout_.caches;
    } else if (guestPath.size() > cachesView.size() &&
               guestPath.compare(0, cachesView.size(), cachesView) == 0 &&
               guestPath[cachesView.size()] == '/') {
        base = &layout_.caches;
        suffix = guestPath.substr(cachesView.size() + 1);
    } else if (guestPath == "~" || guestPath == homeView) {
        base = &layout_.home;
    } else if (guestPath.starts_with("~/")) {
        if (guestPath.starts_with("~/Library/Caches/")) {
            base = &layout_.caches;
            suffix = guestPath.substr(17);
        } else if (guestPath == "~/Library/Caches") {
            base = &layout_.caches;
        } else {
            base = &layout_.home;
            suffix = guestPath.substr(2);
        }
    } else if (guestPath.size() > homeView.size() &&
               guestPath.compare(0, homeView.size(), homeView) == 0 &&
               guestPath[homeView.size()] == '/') {
        base = &layout_.home;
        suffix = guestPath.substr(homeView.size() + 1);
    } else if (guestPath == tmpView) {
        base = &layout_.temporary;
    } else if (guestPath.starts_with("/tmp/")) {
        base = &layout_.temporary;
        suffix = guestPath.substr(5);
    } else {
        return core::Status::error(core::StatusCode::NotFound,
                                   "guest path is outside the application-owned container namespace");
    }

    fs::path resolved(*base);
    if (!suffix.empty()) resolved /= fs::path(suffix);
    resolved = resolved.lexically_normal();
    const std::string result = resolved.string();
    if (!pathWithin(result, *base)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "translated guest path escaped its container root");
    }

    hostPath = result;
    return core::Status::ok();
}

std::unordered_map<std::string, std::string> ApplicationContainer::guestEnvironment() const {
    return {
        {"HOME", config_.guestHome},
        {"CFFIXED_USER_HOME", config_.guestHome},
        {"TMPDIR", "/tmp"},
    };
}

SandboxRoots ApplicationContainer::sandboxRoots(
    std::string bundleRoot,
    std::vector<std::string> additionalReadOnlyRoots,
    std::vector<std::string> additionalExecutableRoots,
    std::vector<std::string> additionalReadWriteRoots) const {
    SandboxRoots roots;
    roots.bundleRoot = std::move(bundleRoot);
    roots.dataRoot = layout_.home;
    roots.cacheRoot = layout_.caches;
    roots.temporaryRoot = layout_.temporary;
    roots.readOnlyRoots = std::move(additionalReadOnlyRoots);
    roots.readWriteRoots = std::move(additionalReadWriteRoots);
    roots.executableRoots = std::move(additionalExecutableRoots);
    return roots;
}

}  // namespace mosaic::process
