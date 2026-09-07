/*
 * Mosaic — per-guest sandbox policy.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: precompiled path capabilities for guest isolation.
 * Changelog:
 * - 2026-08-28: reject dangerous overlapping/broad sandbox roots at configuration time.
 * - 2026-08-28: initial strict/disabled sandbox policy and hot-path checks.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/process/SandboxCapability.h>

namespace mosaic::process {

enum class SandboxMode {
    Strict,
    Compatible,
    Audit,
    Disabled,
};

enum class SandboxAccess {
    Read,
    Write,
    Execute,
    Metadata,
    Create,
    Remove,
    Rename,
    Symlink,
};

struct SandboxRoots {
    std::string bundleRoot;
    std::string dataRoot;
    std::string cacheRoot;
    std::string temporaryRoot;
    std::vector<std::string> readOnlyRoots;
    // Explicit shared/VFS mounts that are writable without broadening the
    // application's private data/cache/tmp roots.
    std::vector<std::string> readWriteRoots;
    std::vector<std::string> executableRoots;
};

/// Fast, deny-by-default per-guest path policy.
///
/// The policy performs no filesystem I/O in `allows()`: all roots are validated
/// and normalized once during launch preparation, then access checks reduce to
/// traversal rejection plus component-boundary prefix comparisons. This makes
/// it suitable for libc/VFS hot paths without adding syscall-scale overhead.
///
/// This class is a policy component, not by itself an OS security boundary.
/// The AOT runner must also keep guests in a separate process and validate
/// symlinks during staging so a pre-existing link cannot escape an allowed root.
class SandboxPolicy {
  public:
    explicit SandboxPolicy(SandboxMode mode = SandboxMode::Strict) : mode_(mode) {}

    core::Status configure(SandboxRoots roots);

    /// Configure the policy from explicit preopened capabilities. This is the
    /// preferred contract for brokers and future portal/user-grant flows.
    core::Status configureCapabilities(std::vector<SandboxCapability> capabilities);

    void setMode(SandboxMode mode) noexcept { mode_ = mode; }
    SandboxMode mode() const noexcept { return mode_; }
    bool configured() const noexcept { return configured_; }

    bool allows(std::string_view absolutePath, SandboxAccess access) const noexcept;

    /// Evaluate the configured policy even when the public mode is Audit or
    /// Disabled. This is useful for compatibility telemetry without blocking
    /// the guest.
    bool wouldAllow(std::string_view absolutePath, SandboxAccess access) const noexcept;

    /// Explain both the underlying policy decision and the effective result
    /// after Audit/Disabled compatibility bypasses are applied.
    SandboxDecision evaluate(std::string_view absolutePath,
                             SandboxAccess access) const noexcept;

    const std::vector<SandboxCapability>& capabilities() const noexcept {
        return capabilities_;
    }

    /// Used by staging/import code before the fast path becomes active.
    /// `resolvedTarget` must already be the canonical target of the symlink.
    bool allowsResolvedSymlink(std::string_view linkPath,
                               std::string_view resolvedTarget) const noexcept;

    static bool isSafeAbsolutePath(std::string_view path) noexcept;

  private:
    static std::string_view darwinPathAlias(std::string_view path) noexcept;
    static bool pathWithin(std::string_view path, std::string_view root) noexcept;
    static bool pathIsAncestorOf(std::string_view path, std::string_view root) noexcept;
    static bool rootsOverlap(std::string_view left, std::string_view right) noexcept;
    static bool containsUnsafeComponent(std::string_view path) noexcept;
    static core::Status normalizeRoot(std::string& root, std::string_view label);
    static core::Status validateRootRelationships(const SandboxRoots& roots);

    bool allowsRead(std::string_view path) const noexcept;
    bool allowsMetadata(std::string_view path) const noexcept;
    bool allowsWrite(std::string_view path) const noexcept;
    bool allowsExecute(std::string_view path) const noexcept;

    SandboxMode mode_ = SandboxMode::Strict;
    SandboxRoots roots_;
    std::vector<SandboxCapability> capabilities_;
    bool configured_ = false;
};

} // namespace mosaic::process
