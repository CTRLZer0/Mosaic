/*
 * Mosaic — atomic runtime package store.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Staging, atomic activation and rollback for updateable runtimes.
 * Changelog:
 * - 2026-08-29: enumerate installed package identities for automatic bootstrap.
 * - 2026-08-29: persist/read manifests beside installed versions.
 * - 2026-08-29: initial implementation contract.
 */
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/runtime/RuntimePackage.h>

namespace mosaic::runtime {

class RuntimePackageStore {
public:
    explicit RuntimePackageStore(std::filesystem::path root);

    core::Status prepare();
    std::filesystem::path createStagingPath(std::string_view packageID,
                                            std::string_view version) const;

    /// Finalizes content that has already been downloaded and hash-verified.
    /// Platform-specific code signing may be performed either before this call
    /// or while staging the package into an isolated runner identity.
    core::Status installVerified(const RuntimePackageManifest& manifest,
                                 const std::filesystem::path& stagingDirectory,
                                 bool replaceExisting = false);

    core::Status activate(std::string_view packageID, std::string_view version);
    core::Status rollback(std::string_view packageID);

    std::vector<std::string> packageIDs() const;
    std::optional<std::string> activeVersion(std::string_view packageID) const;
    std::optional<std::string> previousVersion(std::string_view packageID) const;
    core::Status manifestForVersion(std::string_view packageID,
                                    std::string_view version,
                                    RuntimePackageManifest& out) const;
    core::Status activeManifest(std::string_view packageID,
                                RuntimePackageManifest& out) const;
    std::filesystem::path packageVersionRoot(std::string_view packageID,
                                             std::string_view version) const;

    const std::filesystem::path& root() const { return root_; }

private:
    core::Status writePointerAtomically(const std::filesystem::path& path,
                                        std::string_view value) const;
    std::optional<std::string> readPointer(const std::filesystem::path& path) const;
    bool validComponent(std::string_view value) const;

    std::filesystem::path root_;
};

}  // namespace mosaic::runtime
