/*
 * Mosaic — per-guest sandbox policy.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: zero-I/O capability checks for guest filesystem isolation.
 * Changelog:
 * - 2026-08-28: initial strict policy implementation.
 */
#include <mosaic/process/SandboxPolicy.h>

#include <algorithm>

namespace mosaic::process {

namespace {

bool hasNul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

void stripTrailingSlashes(std::string& value) {
    while (value.size() > 1 && value.back() == '/') value.pop_back();
}

}  // namespace

core::Status SandboxPolicy::normalizeRoot(std::string& root, std::string_view label) {
    if (!isSafeAbsolutePath(root)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(label) + " must be an absolute path without traversal");
    }
    stripTrailingSlashes(root);
    return core::Status::ok();
}

core::Status SandboxPolicy::configure(SandboxRoots roots) {
    configured_ = false;

    for (auto* root : {&roots.bundleRoot, &roots.dataRoot, &roots.cacheRoot,
                       &roots.temporaryRoot}) {
        const auto status = normalizeRoot(*root, "sandbox root");
        if (!status) return status;
    }
    for (auto& root : roots.readOnlyRoots) {
        const auto status = normalizeRoot(root, "read-only sandbox root");
        if (!status) return status;
    }
    for (auto& root : roots.executableRoots) {
        const auto status = normalizeRoot(root, "executable sandbox root");
        if (!status) return status;
    }

    // Remove duplicate roots once, before any guest code runs. Keeping the hot
    // path branch-only is more important than saving a few bytes here.
    const auto deduplicate = [](std::vector<std::string>& values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    };
    deduplicate(roots.readOnlyRoots);
    deduplicate(roots.executableRoots);

    roots_ = std::move(roots);
    configured_ = true;
    return core::Status::ok();
}

bool SandboxPolicy::containsTraversal(std::string_view path) noexcept {
    size_t componentStart = 0;
    while (componentStart <= path.size()) {
        const auto slash = path.find('/', componentStart);
        const auto end = slash == std::string_view::npos ? path.size() : slash;
        if (path.substr(componentStart, end - componentStart) == "..") return true;
        if (slash == std::string_view::npos) break;
        componentStart = slash + 1;
    }
    return false;
}

bool SandboxPolicy::isSafeAbsolutePath(std::string_view path) noexcept {
    return !path.empty() && path.front() == '/' && !hasNul(path) && !containsTraversal(path);
}

bool SandboxPolicy::pathWithin(std::string_view path, std::string_view root) noexcept {
    if (root.empty() || path.size() < root.size() || path.substr(0, root.size()) != root) {
        return false;
    }
    return path.size() == root.size() || root == "/" || path[root.size()] == '/';
}

bool SandboxPolicy::allowsRead(std::string_view path) const noexcept {
    if (pathWithin(path, roots_.bundleRoot) || pathWithin(path, roots_.dataRoot) ||
        pathWithin(path, roots_.cacheRoot) || pathWithin(path, roots_.temporaryRoot)) {
        return true;
    }
    for (const auto& root : roots_.readOnlyRoots) {
        if (pathWithin(path, root)) return true;
    }
    return false;
}

bool SandboxPolicy::allowsWrite(std::string_view path) const noexcept {
    return pathWithin(path, roots_.dataRoot) || pathWithin(path, roots_.cacheRoot) ||
           pathWithin(path, roots_.temporaryRoot);
}

bool SandboxPolicy::allowsExecute(std::string_view path) const noexcept {
    if (pathWithin(path, roots_.bundleRoot)) return true;
    for (const auto& root : roots_.executableRoots) {
        if (pathWithin(path, root)) return true;
    }
    return false;
}

bool SandboxPolicy::allows(std::string_view absolutePath, SandboxAccess access) const noexcept {
    if (mode_ == SandboxMode::Disabled) return true;
    if (!configured_ || !isSafeAbsolutePath(absolutePath)) return false;

    switch (access) {
        case SandboxAccess::Read:
        case SandboxAccess::Metadata:
            return allowsRead(absolutePath);
        case SandboxAccess::Write:
            return allowsWrite(absolutePath);
        case SandboxAccess::Execute:
            return allowsExecute(absolutePath);
    }
    return false;
}

bool SandboxPolicy::allowsResolvedSymlink(std::string_view linkPath,
                                          std::string_view resolvedTarget) const noexcept {
    if (mode_ == SandboxMode::Disabled) return true;
    if (!configured_ || !isSafeAbsolutePath(linkPath) || !isSafeAbsolutePath(resolvedTarget)) {
        return false;
    }

    // A link is safe only if both the link and its canonical target remain
    // inside roots already granted for reading. Write/execute permissions are
    // checked separately when the target is actually used.
    return allowsRead(linkPath) && allowsRead(resolvedTarget);
}

}  // namespace mosaic::process
