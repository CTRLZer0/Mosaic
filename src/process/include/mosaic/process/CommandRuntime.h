/*
 * Mosaic — virtual command runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: In-process POSIX-style command execution for macOS guests running
 *         where iOS cannot create ordinary child processes.
 * Changelog:
 * - 2026-08-29: add isolated launcher hook for PATH-resolved native executables.
 * - 2026-08-29: expose environment-aware PATH command lookup.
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
class ExecutableLauncher;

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

class CommandRuntime {
public:
    explicit CommandRuntime(CommandLimits limits = {},
                            std::shared_ptr<ToolRegistry> toolRegistry = {},
                            std::shared_ptr<ExecutableLauncher> executableLauncher = {});

    CommandResult run(std::string_view commandLine, CommandEnvironment& environment) const;
    CommandResult runArgv(const std::vector<std::string>& arguments,
                          CommandEnvironment& environment,
                          std::string_view standardInput = {}) const;

    bool supports(std::string_view command) const;
    bool supports(std::string_view command, CommandEnvironment& environment) const;
    std::vector<std::string> supportedCommands() const;
    const CommandLimits& limits() const { return limits_; }
    std::shared_ptr<ToolRegistry> toolRegistry() const { return toolRegistry_; }
    std::shared_ptr<ExecutableLauncher> executableLauncher() const { return executableLauncher_; }

private:
    CommandLimits limits_;
    std::shared_ptr<ToolRegistry> toolRegistry_;
    std::shared_ptr<ExecutableLauncher> executableLauncher_;
};

}  // namespace mosaic::process
