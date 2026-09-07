/*
 * Mosaic — per-guest sandbox policy.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: zero-I/O capability checks for guest filesystem isolation.
 * Changelog:
 * - 2026-09-07: add compatibility/audit modes, shared writable grants and metadata-aware traversal.
 * - 2026-08-28: validate root separation so configuration cannot silently weaken isolation.
 * - 2026-08-28: initial strict policy implementation.
 */
#include <mosaic/process/SandboxPolicy.h>

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace mosaic::process {

namespace {

bool hasNul(std::string_view value) noexcept {
    return value.find('\0') != std::string_view::npos;
}

void stripTrailingSlashes(std::string& value) {
    while (value.size() > 1 && value.back() == '/')
        value.pop_back();
}

core::Status invalidRoots(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

constexpr std::array<std::string_view, 4> kCompatibilityReadRoots{
    "/System/Library",
    "/Library/Frameworks",
    "/usr/lib",
    "/usr/share",
};

constexpr SandboxCapabilityRights kReadRights =
    SandboxCapabilityRight::Metadata | SandboxCapabilityRight::Read;
constexpr SandboxCapabilityRights kWritableRights =
    kReadRights | SandboxCapabilityRight::Write | SandboxCapabilityRight::Create |
    SandboxCapabilityRight::Remove | SandboxCapabilityRight::Rename |
    SandboxCapabilityRight::Symlink;
constexpr SandboxCapabilityRights kExecutableRights =
    kReadRights | SandboxCapabilityRight::Execute;

SandboxCapabilityRight rightForAccess(SandboxAccess access) noexcept {
    switch (access) {
    case SandboxAccess::Read: return SandboxCapabilityRight::Read;
    case SandboxAccess::Write: return SandboxCapabilityRight::Write;
    case SandboxAccess::Execute: return SandboxCapabilityRight::Execute;
    case SandboxAccess::Metadata: return SandboxCapabilityRight::Metadata;
    case SandboxAccess::Create: return SandboxCapabilityRight::Create;
    case SandboxAccess::Remove: return SandboxCapabilityRight::Remove;
    case SandboxAccess::Rename: return SandboxCapabilityRight::Rename;
    case SandboxAccess::Symlink: return SandboxCapabilityRight::Symlink;
    }
    return SandboxCapabilityRight::None;
}

bool mutatesFilesystem(SandboxCapabilityRights rights) noexcept {
    return sandboxHasRight(rights, SandboxCapabilityRight::Write) ||
           sandboxHasRight(rights, SandboxCapabilityRight::Create) ||
           sandboxHasRight(rights, SandboxCapabilityRight::Remove) ||
           sandboxHasRight(rights, SandboxCapabilityRight::Rename) ||
           sandboxHasRight(rights, SandboxCapabilityRight::Symlink);
}

} // namespace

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
    std::vector<std::string_view> writable{
        roots.dataRoot,
        roots.cacheRoot,
        roots.temporaryRoot,
    };
    writable.reserve(writable.size() + roots.readWriteRoots.size());
    for (const auto& root : roots.readWriteRoots)
        writable.push_back(root);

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
                return invalidRoots("writable sandbox roots must be disjoint");
            }
        }
    }

    for (const auto& readOnly : roots.readOnlyRoots) {
        if (readOnly == "/") {
            return invalidRoots("read-only sandbox roots may not grant the filesystem root");
        }
        if (rootsOverlap(readOnly, roots.bundleRoot)) {
            return invalidRoots("read-only shared roots must not overlap the private app bundle");
        }
        for (const auto writableRoot : writable) {
            if (rootsOverlap(readOnly, writableRoot)) {
                return invalidRoots("read-only and writable sandbox roots must not overlap");
            }
        }
    }

    for (const auto& executable : roots.executableRoots) {
        if (executable == "/") {
            return invalidRoots("executable sandbox roots may not grant the filesystem root");
        }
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

    for (auto* root :
         {&roots.bundleRoot, &roots.dataRoot, &roots.cacheRoot, &roots.temporaryRoot}) {
        const auto status = normalizeRoot(*root, "sandbox root");
        if (!status)
            return status;
    }
    for (auto& root : roots.readOnlyRoots) {
        const auto status = normalizeRoot(root, "read-only sandbox root");
        if (!status)
            return status;
    }
    for (auto& root : roots.readWriteRoots) {
        const auto status = normalizeRoot(root, "shared writable sandbox root");
        if (!status)
            return status;
    }
    for (auto& root : roots.executableRoots) {
        const auto status = normalizeRoot(root, "executable sandbox root");
        if (!status)
            return status;
    }

    const auto deduplicate = [](std::vector<std::string>& values) {
        std::sort(values.begin(), values.end());
        values.erase(std::unique(values.begin(), values.end()), values.end());
    };
    deduplicate(roots.readOnlyRoots);
    deduplicate(roots.readWriteRoots);
    deduplicate(roots.executableRoots);

    const auto relationshipStatus = validateRootRelationships(roots);
    if (!relationshipStatus)
        return relationshipStatus;

    roots_ = std::move(roots);

    std::vector<SandboxCapability> capabilities;
    capabilities.reserve(4 + roots_.readOnlyRoots.size() + roots_.readWriteRoots.size() +
                         roots_.executableRoots.size() + kCompatibilityReadRoots.size());
    capabilities.push_back({roots_.bundleRoot, kExecutableRights,
                            SandboxCapabilityOrigin::ApplicationBundle,
                            SandboxCapabilityLifetime::Launch});
    capabilities.push_back({roots_.dataRoot, kWritableRights,
                            SandboxCapabilityOrigin::PrivateData,
                            SandboxCapabilityLifetime::Persistent});
    capabilities.push_back({roots_.cacheRoot, kWritableRights,
                            SandboxCapabilityOrigin::Cache,
                            SandboxCapabilityLifetime::Persistent});
    capabilities.push_back({roots_.temporaryRoot, kWritableRights,
                            SandboxCapabilityOrigin::Temporary,
                            SandboxCapabilityLifetime::Session});
    for (const auto& root : roots_.readOnlyRoots) {
        capabilities.push_back({root, kReadRights, SandboxCapabilityOrigin::SystemRuntime,
                                SandboxCapabilityLifetime::Launch});
    }
    for (const auto& root : roots_.readWriteRoots) {
        capabilities.push_back({root, kWritableRights, SandboxCapabilityOrigin::Workspace,
                                SandboxCapabilityLifetime::Session});
    }
    for (const auto& root : roots_.executableRoots) {
        capabilities.push_back({root, kExecutableRights, SandboxCapabilityOrigin::MosaicRuntime,
                                SandboxCapabilityLifetime::Launch});
    }
    for (const auto root : kCompatibilityReadRoots) {
        capabilities.push_back({std::string(root), kReadRights,
                                SandboxCapabilityOrigin::Compatibility,
                                SandboxCapabilityLifetime::Launch});
    }
    return configureCapabilities(std::move(capabilities));
}

core::Status SandboxPolicy::configureCapabilities(
    std::vector<SandboxCapability> capabilities) {
    configured_ = false;
    for (auto& capability : capabilities) {
        const auto status = normalizeRoot(capability.root, "sandbox capability root");
        if (!status) return status;
        if (capability.root == "/") {
            return invalidRoots("sandbox capabilities may not grant the filesystem root");
        }
        if (capability.rights == 0) {
            return invalidRoots("sandbox capability must grant at least one right");
        }
        if (sandboxHasRight(capability.rights, SandboxCapabilityRight::Execute) &&
            mutatesFilesystem(capability.rights)) {
            return invalidRoots("a single sandbox capability may not be writable and executable");
        }
    }

    for (size_t left = 0; left < capabilities.size(); ++left) {
        for (size_t right = left + 1; right < capabilities.size(); ++right) {
            if (!rootsOverlap(capabilities[left].root, capabilities[right].root)) continue;
            const bool leftWritable = mutatesFilesystem(capabilities[left].rights);
            const bool rightWritable = mutatesFilesystem(capabilities[right].rights);
            const bool leftExecutable = sandboxHasRight(
                capabilities[left].rights, SandboxCapabilityRight::Execute);
            const bool rightExecutable = sandboxHasRight(
                capabilities[right].rights, SandboxCapabilityRight::Execute);
            if ((leftWritable && rightExecutable) || (rightWritable && leftExecutable)) {
                return invalidRoots("writable and executable sandbox capabilities may not overlap");
            }
        }
    }

    std::sort(capabilities.begin(), capabilities.end(),
              [](const SandboxCapability& left, const SandboxCapability& right) {
                  if (left.root.size() != right.root.size()) return left.root.size() > right.root.size();
                  if (left.root != right.root) return left.root < right.root;
                  return static_cast<unsigned>(left.origin) < static_cast<unsigned>(right.origin);
              });
    capabilities_ = std::move(capabilities);
    configured_ = true;
    return core::Status::ok();
}

bool SandboxPolicy::containsUnsafeComponent(std::string_view path) noexcept {
    size_t componentStart = 0;
    while (componentStart <= path.size()) {
        const auto slash = path.find('/', componentStart);
        const auto end = slash == std::string_view::npos ? path.size() : slash;
        const auto component = path.substr(componentStart, end - componentStart);
        if (component == "." || component == "..")
            return true;
        if (slash == std::string_view::npos)
            break;
        componentStart = slash + 1;
    }
    return false;
}

bool SandboxPolicy::isSafeAbsolutePath(std::string_view path) noexcept {
    return !path.empty() && path.front() == '/' && !hasNul(path) && !containsUnsafeComponent(path);
}

std::string_view SandboxPolicy::darwinPathAlias(std::string_view path) noexcept {
    // Only namespaces that Darwin actually exposes through /private aliases
    // are equivalent. Treating arbitrary /private/X as /X could merge two
    // unrelated security namespaces and create a prefix-policy bypass.
    constexpr std::array<std::string_view, 3> aliases{
        "/private/var", "/private/tmp", "/private/etc"};
    for (const auto alias : aliases) {
        if (path == alias ||
            (path.size() > alias.size() && path.starts_with(alias) && path[alias.size()] == '/')) {
            return path.substr(std::string_view("/private").size());
        }
    }
    return path;
}

bool SandboxPolicy::pathWithin(std::string_view path, std::string_view root) noexcept {
    path = darwinPathAlias(path);
    root = darwinPathAlias(root);
    if (root.empty() || path.size() < root.size() || path.substr(0, root.size()) != root) {
        return false;
    }
    return path.size() == root.size() || root == "/" || path[root.size()] == '/';
}

bool SandboxPolicy::pathIsAncestorOf(std::string_view path, std::string_view root) noexcept {
    return pathWithin(root, path);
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
        if (pathWithin(path, root))
            return true;
    }
    for (const auto& root : roots_.readWriteRoots) {
        if (pathWithin(path, root))
            return true;
    }
    // Loading/executing an immutable image necessarily requires reading it.
    for (const auto& root : roots_.executableRoots) {
        if (pathWithin(path, root))
            return true;
    }
    if (mode_ == SandboxMode::Compatible || mode_ == SandboxMode::Audit) {
        for (const auto root : kCompatibilityReadRoots) {
            if (pathWithin(path, root))
                return true;
        }
    }
    return false;
}

bool SandboxPolicy::allowsMetadata(std::string_view path) const noexcept {
    if (allowsRead(path))
        return true;

    // Desktop runtimes commonly stat/access each ancestor before opening the
    // actual permitted object. Metadata-only traversal of an ancestor does not
    // expose file contents and removes a large class of false denials.
    const auto ancestorOf = [path](std::string_view root) { return pathIsAncestorOf(path, root); };
    if (ancestorOf(roots_.bundleRoot) || ancestorOf(roots_.dataRoot) ||
        ancestorOf(roots_.cacheRoot) || ancestorOf(roots_.temporaryRoot)) {
        return true;
    }
    for (const auto& root : roots_.readOnlyRoots) {
        if (ancestorOf(root))
            return true;
    }
    for (const auto& root : roots_.readWriteRoots) {
        if (ancestorOf(root))
            return true;
    }
    for (const auto& root : roots_.executableRoots) {
        if (ancestorOf(root))
            return true;
    }
    if (mode_ == SandboxMode::Compatible || mode_ == SandboxMode::Audit) {
        for (const auto root : kCompatibilityReadRoots) {
            if (ancestorOf(root))
                return true;
        }
    }
    return false;
}

bool SandboxPolicy::allowsWrite(std::string_view path) const noexcept {
    if (pathWithin(path, roots_.dataRoot) || pathWithin(path, roots_.cacheRoot) ||
        pathWithin(path, roots_.temporaryRoot)) {
        return true;
    }
    for (const auto& root : roots_.readWriteRoots) {
        if (pathWithin(path, root))
            return true;
    }
    return false;
}

bool SandboxPolicy::allowsExecute(std::string_view path) const noexcept {
    if (pathWithin(path, roots_.bundleRoot))
        return true;
    for (const auto& root : roots_.executableRoots) {
        if (pathWithin(path, root))
            return true;
    }
    return false;
}

SandboxDecision SandboxPolicy::evaluate(std::string_view absolutePath,
                                        SandboxAccess access) const noexcept {
    SandboxDecision decision;
    if (!configured_) {
        decision.disposition = SandboxDecisionDisposition::DeniedUnconfigured;
    } else if (!isSafeAbsolutePath(absolutePath)) {
        decision.disposition = SandboxDecisionDisposition::DeniedUnsafePath;
    } else {
        const SandboxCapabilityRight requestedRight = rightForAccess(access);
        for (const auto& capability : capabilities_) {
            if (capability.origin == SandboxCapabilityOrigin::Compatibility &&
                mode_ != SandboxMode::Compatible && mode_ != SandboxMode::Audit) {
                continue;
            }
            const bool inScope = access == SandboxAccess::Metadata
                ? (pathWithin(absolutePath, capability.root) ||
                   pathIsAncestorOf(absolutePath, capability.root))
                : pathWithin(absolutePath, capability.root);
            if (!inScope || !sandboxHasRight(capability.rights, requestedRight)) continue;
            decision.policyAllowed = true;
            decision.matchedOrigin = capability.origin;
            decision.matchedRights = capability.rights;
            decision.disposition = SandboxDecisionDisposition::AllowedCapability;
            break;
        }
        if (!decision.policyAllowed) {
            decision.disposition = SandboxDecisionDisposition::DeniedNoCapability;
        }
    }

    if (mode_ == SandboxMode::Disabled) {
        decision.effectiveAllowed = true;
        if (!decision.policyAllowed) {
            decision.disposition = SandboxDecisionDisposition::AllowedDisabledBypass;
        }
    } else if (mode_ == SandboxMode::Audit) {
        decision.effectiveAllowed = true;
        if (!decision.policyAllowed) {
            decision.disposition = SandboxDecisionDisposition::AllowedAuditBypass;
        }
    } else {
        decision.effectiveAllowed = decision.policyAllowed;
    }
    return decision;
}

bool SandboxPolicy::wouldAllow(std::string_view absolutePath, SandboxAccess access) const noexcept {
    return evaluate(absolutePath, access).policyAllowed;
}

bool SandboxPolicy::allows(std::string_view absolutePath, SandboxAccess access) const noexcept {
    return evaluate(absolutePath, access).effectiveAllowed;
}

bool SandboxPolicy::allowsResolvedSymlink(std::string_view linkPath,
                                          std::string_view resolvedTarget) const noexcept {
    if (mode_ == SandboxMode::Disabled || mode_ == SandboxMode::Audit)
        return true;
    if (!configured_ || !isSafeAbsolutePath(linkPath) || !isSafeAbsolutePath(resolvedTarget)) {
        return false;
    }

    return wouldAllow(linkPath, SandboxAccess::Read) &&
           wouldAllow(resolvedTarget, SandboxAccess::Read);
}

} // namespace mosaic::process
