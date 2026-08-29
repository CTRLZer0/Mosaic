/*
 * Mosaic — persistent userland runtime host.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Hosts shared in-process tools/runtimes and creates isolated persistent
 *         command sessions for terminals and agent harnesses.
 * Changelog:
 * - 2026-08-29: share generation-bound native executable launcher with sessions.
 * - 2026-08-29: add persistent HOME/PATH/environment-backed sessions.
 * - 2026-08-29: bind host, sessions and long-lived processes to one runner generation.
 * - 2026-08-29: expose long-lived runtime processes from session snapshots.
 * - 2026-08-29: initial userland host and persistent session model.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/RuntimeAdapter.h>
#include <mosaic/process/ToolRegistry.h>

namespace mosaic::process { class ExecutableLauncher; }

namespace mosaic::runtime {

class UserlandRuntimeLifetime;
class UserlandEnvironmentProfile;

struct UserlandRuntimeIdentity {
    size_t slotIndex = 0;
    uint64_t generation = 0;
    std::string appGroupIdentifier;

    bool generationBound() const noexcept { return generation != 0; }
    bool valid() const noexcept { return !generationBound() || !appGroupIdentifier.empty(); }
};

struct UserlandSessionConfig {
    std::filesystem::path root;
    std::filesystem::path cwd;
    std::unordered_map<std::string, std::string> environment;
};

using RuntimeAdapterMap =
    std::unordered_map<std::string, std::shared_ptr<process::RuntimeAdapter>>;

class UserlandSession {
public:
    process::CommandResult run(std::string_view commandLine);
    process::CommandResult runArgv(const std::vector<std::string>& arguments,
                                   std::string_view standardInput = {});
    std::unique_ptr<process::RuntimeProcess> createProcess(
        std::vector<std::string> arguments,
        bool terminal = false,
        process::TerminalSize terminalSize = {});

    bool supports(std::string_view command) const;
    std::vector<std::string> supportedCommands() const;
    bool active() const;
    const process::CommandEnvironment& environment() const { return environment_; }

private:
    friend class UserlandRuntimeHost;
    UserlandSession(process::CommandLimits limits,
                    std::shared_ptr<process::ToolRegistry> registry,
                    std::shared_ptr<process::ExecutableLauncher> executableLauncher,
                    RuntimeAdapterMap runtimeAdapters,
                    std::shared_ptr<UserlandRuntimeLifetime> lifetime,
                    UserlandSessionConfig config,
                    std::shared_ptr<UserlandEnvironmentProfile> persistentProfile = {});
    void persistEnvironment();

    process::CommandRuntime runtime_;
    process::CommandEnvironment environment_;
    RuntimeAdapterMap runtimeAdapters_;
    std::shared_ptr<UserlandRuntimeLifetime> lifetime_;
    std::shared_ptr<UserlandEnvironmentProfile> persistentProfile_;
};

class UserlandRuntimeHost {
public:
    explicit UserlandRuntimeHost(process::CommandLimits limits = {});
    UserlandRuntimeHost(UserlandRuntimeIdentity identity,
                        process::CommandLimits limits = {});
    ~UserlandRuntimeHost();

    UserlandRuntimeHost(const UserlandRuntimeHost&) = delete;
    UserlandRuntimeHost& operator=(const UserlandRuntimeHost&) = delete;

    bool installRuntime(const std::shared_ptr<process::RuntimeAdapter>& adapter);
    bool installTool(std::string name,
                     process::ToolRegistry::Handler handler,
                     std::string description = {});
    void setExecutableLauncher(std::shared_ptr<process::ExecutableLauncher> launcher);

    std::unique_ptr<UserlandSession> createSession(UserlandSessionConfig config) const;
    std::unique_ptr<UserlandSession> createPersistentSession(
        std::filesystem::path root,
        std::string userName = "admin") const;

    void invalidate();
    bool active() const;
    const UserlandRuntimeIdentity& identity() const noexcept { return identity_; }
    std::shared_ptr<process::ToolRegistry> toolRegistry() const { return registry_; }
    const process::CommandLimits& limits() const { return limits_; }

private:
    std::unique_ptr<UserlandSession> createSessionWithProfile(
        UserlandSessionConfig config,
        std::shared_ptr<UserlandEnvironmentProfile> profile) const;

    UserlandRuntimeIdentity identity_;
    process::CommandLimits limits_;
    std::shared_ptr<process::ToolRegistry> registry_;
    std::shared_ptr<UserlandRuntimeLifetime> lifetime_;
    mutable std::mutex runtimeMutex_;
    RuntimeAdapterMap runtimeAdapters_;
    std::shared_ptr<process::ExecutableLauncher> executableLauncher_;
};

}  // namespace mosaic::runtime
