/*
 * Mosaic — virtual command runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: In-process POSIX-style command execution for macOS guests running
 *         where iOS cannot create ordinary child processes.
 * Changelog:
 * - 2026-08-29: allow external in-process tools through ToolRegistry.
 * - 2026-08-27: initial bounded shell parser and virtual command set.
 */
#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mosaic::process {

class ToolRegistry;

struct CommandLimits {
    size_t maxCommandBytes = 64 * 1024;
    size_t maxInputBytes = 4 * 1024 * 1024;
    size_t maxOutputBytes = 8 * 1024 * 1024;
    size_t maxArguments = 256;
    size_t maxCommands = 32;
};

struct CommandEnvironment {
    std::filesystem::path root;
    std::filesystem::path cwd;
    std::unordered_map<std::string, std::string> variables;
};

struct CommandResult {
    int exitCode = 0;
    std::string stdoutText;
    std::string stderrText;
    bool outputTruncated = false;
};

/// Executes a deliberately bounded shell-compatible subset entirely inside the
/// Mosaic process. Unknown host executables are never launched. Optional tools
/// registered through ToolRegistry run in-process under the same environment,
/// sandbox root and output limits as the built-in command set.
class CommandRuntime {
public:
    explicit CommandRuntime(CommandLimits limits = {},
                            std::shared_ptr<ToolRegistry> toolRegistry = {});

    CommandResult run(std::string_view commandLine, CommandEnvironment& environment) const;
    CommandResult runArgv(const std::vector<std::string>& arguments,
                          CommandEnvironment& environment,
                          std::string_view standardInput = {}) const;

    bool supports(std::string_view command) const;
    std::vector<std::string> supportedCommands() const;
    const CommandLimits& limits() const { return limits_; }

    void setToolRegistry(std::shared_ptr<ToolRegistry> toolRegistry);
    std::shared_ptr<ToolRegistry> toolRegistry() const { return toolRegistry_; }

private:
    CommandLimits limits_;
    std::shared_ptr<ToolRegistry> toolRegistry_;
};

}  // namespace mosaic::process
