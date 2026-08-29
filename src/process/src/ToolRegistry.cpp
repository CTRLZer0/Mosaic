/*
 * Mosaic — extensible userland tool registry implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Thread-safe registration and invocation of in-process userland tools.
 * Changelog:
 * - 2026-08-29: add caller-runtime context while preserving legacy handlers.
 * - 2026-08-29: make grouped runtime/alias registration atomic under one lock.
 * - 2026-08-29: reject path-like names at registration and keep lookup normalization read-only.
 * - 2026-08-29: initial registry implementation.
 */
#include <mosaic/process/ToolRegistry.h>

#include <algorithm>
#include <cctype>
#include <exception>
#include <unordered_set>
#include <utility>

namespace mosaic::process {

namespace {
CommandResult toolFailure(std::string_view name, std::string_view reason) {
    CommandResult result;
    result.exitCode = 70;
    result.stderrText = std::string(name) + ": " + std::string(reason) + "\n";
    return result;
}
}  // namespace

std::string ToolRegistry::normalizeName(std::string_view command) {
    const size_t slash = command.find_last_of('/');
    if (slash != std::string_view::npos) command.remove_prefix(slash + 1);
    return std::string(command);
}

bool ToolRegistry::validName(std::string_view name) {
    if (name.empty() || name.size() > 128) return false;
    for (const unsigned char ch : name) {
        if (std::isalnum(ch) != 0 || ch == '_' || ch == '-' || ch == '.' || ch == '+') continue;
        return false;
    }
    return true;
}

bool ToolRegistry::validRegistrationName(std::string_view name) {
    return name.find('/') == std::string_view::npos &&
        name.find('\\') == std::string_view::npos && validName(name);
}

bool ToolRegistry::registerTool(std::string name, Handler handler, std::string description) {
    if (!handler) return false;
    ContextHandler contextual = [handler = std::move(handler)](
        const CommandRuntime*, const std::vector<std::string>& arguments,
        CommandEnvironment& environment, std::string_view standardInput) {
        return handler(arguments, environment, standardInput);
    };
    return registerContextTool(std::move(name), std::move(contextual), std::move(description));
}

bool ToolRegistry::registerContextTool(std::string name,
                                       ContextHandler handler,
                                       std::string description) {
    std::vector<Registration> registrations;
    registrations.push_back(Registration{
        std::move(name), std::move(handler), std::move(description)});
    return registerTools(std::move(registrations));
}

bool ToolRegistry::registerTools(std::vector<Registration> registrations) {
    if (registrations.empty()) return false;
    std::unordered_set<std::string> batchNames;
    batchNames.reserve(registrations.size());
    for (const auto& registration : registrations) {
        if (!validRegistrationName(registration.name) || !registration.handler) return false;
        if (!batchNames.insert(registration.name).second) return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& registration : registrations) {
        if (entries_.find(registration.name) != entries_.end()) return false;
    }
    for (auto& registration : registrations) {
        entries_.emplace(
            std::move(registration.name),
            Entry{std::move(registration.handler), std::move(registration.description)});
    }
    return true;
}

bool ToolRegistry::unregisterTool(std::string_view name) {
    const std::string normalized = normalizeName(name);
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.erase(normalized) != 0;
}

bool ToolRegistry::supports(std::string_view command) const {
    const std::string normalized = normalizeName(command);
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.find(normalized) != entries_.end();
}

std::vector<ToolRegistry::ToolInfo> ToolRegistry::tools() const {
    std::vector<ToolInfo> result;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        result.reserve(entries_.size());
        for (const auto& [name, entry] : entries_) result.push_back(ToolInfo{name, entry.description});
    }
    std::sort(result.begin(), result.end(), [](const ToolInfo& lhs, const ToolInfo& rhs) {
        return lhs.name < rhs.name;
    });
    return result;
}

CommandResult ToolRegistry::run(std::string_view command,
                                const std::vector<std::string>& arguments,
                                CommandEnvironment& environment,
                                std::string_view standardInput,
                                const CommandRuntime* callerRuntime) const {
    const std::string normalized = normalizeName(command);
    ContextHandler handler;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto iterator = entries_.find(normalized);
        if (iterator == entries_.end()) {
            CommandResult result;
            result.exitCode = 127;
            result.stderrText = normalized + ": command not found\n";
            return result;
        }
        handler = iterator->second.handler;
    }

    try {
        return handler(callerRuntime, arguments, environment, standardInput);
    } catch (const std::exception& error) {
        return toolFailure(normalized, std::string("tool failed: ") + error.what());
    } catch (...) {
        return toolFailure(normalized, "tool failed with an unknown exception");
    }
}

}  // namespace mosaic::process
