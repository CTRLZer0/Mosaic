/*
 * Mosaic — extensible userland tool registry.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Registers bounded in-process tools that can be exposed through the
 *         virtual command runtime without spawning host processes.
 * Changelog:
 * - 2026-08-29: add atomic multi-tool registration for runtime aliases.
 * - 2026-08-29: initial extensible tool registry for embedded runtimes.
 */
#pragma once

#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/process/CommandRuntime.h>

namespace mosaic::process {

class ToolRegistry {
public:
    using Handler = std::function<CommandResult(
        const std::vector<std::string>& arguments,
        CommandEnvironment& environment,
        std::string_view standardInput)>;

    struct ToolInfo {
        std::string name;
        std::string description;
    };

    struct Registration {
        std::string name;
        Handler handler;
        std::string description;
    };

    /// Registers one bare command name. Registration is intentionally bounded
    /// to names that can safely participate in shell-style lookup.
    bool registerTool(std::string name, Handler handler, std::string description = {});

    /// Registers a group under one lock. The entire batch is rejected if any
    /// name is invalid, duplicated in the batch or already present.
    bool registerTools(std::vector<Registration> registrations);

    bool unregisterTool(std::string_view name);

    bool supports(std::string_view command) const;
    std::vector<ToolInfo> tools() const;

    CommandResult run(std::string_view command,
                      const std::vector<std::string>& arguments,
                      CommandEnvironment& environment,
                      std::string_view standardInput = {}) const;

private:
    struct Entry {
        Handler handler;
        std::string description;
    };

    static std::string normalizeName(std::string_view command);
    static bool validName(std::string_view name);
    static bool validRegistrationName(std::string_view name);

    mutable std::mutex mutex_;
    std::unordered_map<std::string, Entry> entries_;
};

}  // namespace mosaic::process
