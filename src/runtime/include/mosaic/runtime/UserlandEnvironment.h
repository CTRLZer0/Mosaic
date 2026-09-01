/*
 * Mosaic — persistent userland environment profile.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Creates a desktop-like HOME/XDG/PATH layout inside one sandbox and
 *         persists user environment variables independently from Mosaic code.
 * Changelog: 2026-08-29 — initial environment/profile contract.
 */
#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>

#include <mosaic/core/Status.h>
#include <mosaic/process/CommandRuntime.h>

namespace mosaic::runtime {

struct UserlandEnvironmentPaths {
    std::filesystem::path home;
    std::filesystem::path localBin;
    std::filesystem::path configHome;
    std::filesystem::path cacheHome;
    std::filesystem::path dataHome;
    std::filesystem::path stateHome;
    std::filesystem::path npmPrefix;
    std::filesystem::path pythonUserBase;
    std::filesystem::path profileFile;
};

/// Owns the persistent environment metadata for one userland root. All guest
/// values stored in variables are virtual paths (e.g. /home/admin/.local/bin),
/// never host container paths.
class UserlandEnvironmentProfile {
public:
    explicit UserlandEnvironmentProfile(std::filesystem::path root,
                                        std::string userName = "admin");

    core::Status prepare();
    core::Status load(process::CommandEnvironment& environment) const;
    core::Status save(const process::CommandEnvironment& environment) const;

    process::CommandEnvironment makeEnvironment() const;
    const UserlandEnvironmentPaths& paths() const noexcept { return paths_; }
    const std::string& userName() const noexcept { return userName_; }

private:
    std::filesystem::path root_;
    std::string userName_;
    UserlandEnvironmentPaths paths_;
};

}  // namespace mosaic::runtime
