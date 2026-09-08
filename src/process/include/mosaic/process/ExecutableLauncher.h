/*
 * Mosaic — installed executable launcher contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bridges PATH-resolved native executables to the isolated Mosaic
 *         runner instead of attempting host fork/exec or in-process dlopen.
 * Changelog: 2026-08-29 — initial contract.
 */
#pragma once

#include <filesystem>
#include <string_view>
#include <vector>

#include <mosaic/process/CommandRuntime.h>

namespace mosaic::process {

class ExecutableLauncher {
public:
    virtual ~ExecutableLauncher() = default;

    /// Returns true only for images this launcher can safely materialize and
    /// execute in a generation-bound runner (for example arm64 Mach-O CLI).
    virtual bool supportsExecutable(const std::filesystem::path& hostPath) const = 0;

    /// Synchronous shell-facing launch. Implementations may internally use a
    /// long-lived ProcessTransport but must return a bounded CommandResult.
    virtual CommandResult runExecutable(const CommandRuntime& callerRuntime,
                                        const std::filesystem::path& hostPath,
                                        const std::vector<std::string>& arguments,
                                        CommandEnvironment environment,
                                        std::string_view standardInput) = 0;
};

}  // namespace mosaic::process
