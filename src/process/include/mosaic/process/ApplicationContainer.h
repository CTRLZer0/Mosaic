/*
 * Mosaic — persistent per-application guest container.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: versioned guest home/data layout and host-path translation.
 * Changelog:
 * - 2026-08-28: initial persistent container model for isolated application data.
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/process/SandboxPolicy.h>

namespace mosaic::process {

struct ApplicationContainerConfig {
    std::string storageRoot;
    std::string appKey;
    std::string guestHome = "/Users/mosaic";
    uint32_t schemaVersion = 1;
};

struct ApplicationContainerLayout {
    std::string root;
    std::string home;
    std::string desktop;
    std::string documents;
    std::string downloads;
    std::string library;
    std::string applicationSupport;
    std::string preferences;
    std::string caches;
    std::string temporary;
    std::string state;
    std::string snapshots;
};

/// A persistent container belongs to an application identity, not to a runner
/// slot. Runner containers may be wiped between executions while this layout
/// survives and is remounted into whichever isolated runner executes the app.
class ApplicationContainer {
public:
    ApplicationContainer() = default;

    static core::Status open(ApplicationContainerConfig config,
                             ApplicationContainer& out);

    const ApplicationContainerConfig& config() const noexcept { return config_; }
    const ApplicationContainerLayout& layout() const noexcept { return layout_; }

    /// Translate paths that are owned by the guest application container.
    /// System/framework paths intentionally remain unresolved so the VFS/router
    /// can handle them through its own read-only namespace.
    core::Status translateGuestPath(std::string_view guestPath,
                                    std::string& hostPath) const;

    /// Environment entries that make Foundation/libc resolve per-user storage
    /// inside the guest namespace rather than the Mosaic host's own home.
    std::unordered_map<std::string, std::string> guestEnvironment() const;

    /// Build the strict filesystem policy for one execution. The application
    /// bundle is read/execute-only while persistent data and tmp remain scoped
    /// to this container.
    SandboxRoots sandboxRoots(
        std::string bundleRoot,
        std::vector<std::string> additionalReadOnlyRoots = {},
        std::vector<std::string> additionalExecutableRoots = {},
        std::vector<std::string> additionalReadWriteRoots = {}) const;

    static bool validAppKey(std::string_view appKey) noexcept;

private:
    static bool guestPathHasUnsafeComponent(std::string_view path) noexcept;
    static bool pathWithin(std::string_view path, std::string_view root) noexcept;

    ApplicationContainerConfig config_;
    ApplicationContainerLayout layout_;
};

}  // namespace mosaic::process
