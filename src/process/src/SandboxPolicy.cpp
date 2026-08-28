/*
 * Mosaic — per-guest sandbox policy.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: zero-I/O capability checks for guest filesystem isolation.
 * Changelog:
 * - 2026-08-28: validate root separation so configuration cannot silently weaken isolation.
 * - 2026-08-28: initial strict policy implementation.
 */
#include <mosaic/process/SandboxPolicy.h>

#include <algorithm>
#include <array>
#include <utility>

namespace mosaic::process {

namespace {

bool hasNul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

void stripTrailingSlashes(std::string& value) {
    while (value.size() > 1 && value.back() == '/') value.pop_back();
}

core::Status invalidRoots(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

}  // namespace

core::Status SandboxPolicy::normalizeRoot(std::string& root, std::string_view label) {
    if (!isSafeAbsolutePath(root)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(label) +
                                       " must be an absolute canonical path without dot traversal");
    }
    stripTrailingSlashes(root);
    return core::Status::ok();
}

core::Status SandboxPolicy::validateRootRelationships(const SandboxRoots& roots) {
    const std::array<std::string_view, 3> writable{
        roots.dataRoot, roots.cacheRoot, roots.temporaryRoot,
    };

    for (const auto root : writable) {
        if (root == "/") {
            return invalidRoots("writable sandbox roots may not grant the filesystem root");
        }
        if (rootsOverlap(root, roots.bundleRoot)) {
            return invalidRoots("bundle and writable sandbox roots must not overlap");
        }
    }

    for (size_t left = 0; left < writable.size(); ++left) {
        for (size_t right = left + 1; right < writable.size(); ++right) {
            if (rootsOverlap(writable[left], writable[right])) {
                return invalidRoots("data, cache and temporary sandbox roots must be disjoint");
            }
        }
    }

    const std::array<std::string_view, 4> privateRoots{
        roots.bundleRoot, roots.dataRoot, roots.cacheRoot, roots.temporaryRoot,
    };
    for (const auto& readOnly : roots.readOnlyRoots) {
        if (readOnly == "/") {
            return invalidRoots("read-only sandbox roots may not grant the filesystem root");
        }
        // A broad read-only root such as /container would defeat sibling-app
        // isolation even though writes remain blocked. Require external shared
        // roots to stay disjoint from every private per-app root.
        for (const auto privateRoot : privateRoots) {
            if (rootsOverlap(readOnly, privateRoot)) {
                return invalidRoots("read-only shared roots must not overlap private app roots");
            }
        }
    }

    for (const auto& executable : roots.executableRoots) {
        if (executable == "/") {
            return invalidRoots("executable sandbox roots may not grant the filesystem root");
        }
        // Never allow an executable root to overlap writable guest storage.
        // Otherwise the guest could write a new image and immediately promote
        // it to executable through the policy itself.
        for (const auto writableRoot : writable) {
            if (rootsOverlap(executable, writableRoot)) {
                return invalidRoots("executable roots must not overlap writable guest storage");
            }
        }
    }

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

    const auto relationshipStatus = validateRootRelationships(roots);
    if (!relationshipStatus) return relationshipStatus;

    roots_ = std::move(roots);
    configured_ = true;
    return core::Status::ok();
}

bool SandboxPolicy::containsUnsafeComponent(std::string_view path) noexcept {
    size_t componentStart = 0;
    while (componentStart <= path.size()) {
        const auto slash = path.find('/', componentStart);
        const auto end = slash == std::string_view::npos ? path.size() : slash;
        const auto component = path.substr(componentStart, end - componentStart);
        if (component == "." || component == "..") return true;
        if (slash == std::string_view::npos) break;
        componentStart = slash + 1;
    }
    return false;
}

bool SandboxPolicy::isSafeAbsolutePath(std::string_view path) noexcept {
    return !path.empty() && path.front() == '/' && !hasNul(path) &&
           !containsUnsafeComponent(path);
}

bool SandboxPolicy::pathWithin(std::string_view path, std::string_view root) noexcept {
    if (root.empty() || path.size() < root.size() || path.substr(0, root.size()) != root) {
        return false;
    }
    return path.size() == root.size() || root == "/" || path[root.size()] == '/';
}

bool SandboxPolicy::rootsOverlap(std::string_view left, std::string_view right) noexcept {
    return pathWithin(left, right) || pathWithin(right, left);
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
