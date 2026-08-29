/*
 * Mosaic — persistent userland runtime host.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Hosts shared in-process tools/runtimes and creates isolated persistent
 *         command sessions for terminals and agent harnesses.
 * Changelog:
 * - 2026-08-29: initial userland host and persistent session model.
 */
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/RuntimeAdapter.h>
#include <mosaic/process/ToolRegistry.h>

namespace mosaic::runtime {

struct UserlandSessionConfig {
    std::filesystem::path root;
    std::filesystem::path cwd;
    std::unordered_map<std::string, std::string> environment;
};

class UserlandSession {
public:
    process::CommandResult run(std::string_view commandLine);
    process::CommandResult runArgv(const std::vector<std::string>& arguments,
                                   std::string_view standardInput = {});

    bool supports(std::string_view command) const;
    std::vector<std::string> supportedCommands() const;

    const process::CommandEnvironment& environment() const { return environment_; }

private:
    friend class UserlandRuntimeHost;

    UserlandSession(process::CommandLimits limits,
                    std::shared_ptr<process::ToolRegistry> registry,
                    UserlandSessionConfig config);

    process::CommandRuntime runtime_;
    process::CommandEnvironment environment_;
};

/// One host is shared by a runner generation. Runtime/tool providers are shared
/// and thread-safe; each created UserlandSession owns independent cwd/env state.
class UserlandRuntimeHost {
public:
    explicit UserlandRuntimeHost(process::CommandLimits limits = {});

    bool installRuntime(const std::shared_ptr<process::RuntimeAdapter>& adapter);
    bool installTool(std::string name,
                     process::ToolRegistry::Handler handler,
                     std::string description = {});

    std::unique_ptr<UserlandSession> createSession(UserlandSessionConfig config) const;

    std::shared_ptr<process::ToolRegistry> toolRegistry() const { return registry_; }
    const process::CommandLimits& limits() const { return limits_; }

private:
    process::CommandLimits limits_;
    std::shared_ptr<process::ToolRegistry> registry_;
};

}  // namespace mosaic::runtime
