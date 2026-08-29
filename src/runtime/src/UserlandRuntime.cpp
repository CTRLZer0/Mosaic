/*
 * Mosaic — persistent userland runtime host implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Shared runtime/tool installation plus per-session cwd/environment state.
 * Changelog:
 * - 2026-08-29: serialize runtime install/catalog snapshots and refresh stale aliases.
 * - 2026-08-29: add session-scoped long-lived runtime process creation.
 * - 2026-08-29: initial userland host/session implementation.
 */
#include <mosaic/runtime/UserlandRuntime.h>

#include <algorithm>
#include <utility>

namespace mosaic::runtime {

namespace {

std::string runtimeCommandName(std::string_view command) {
    const size_t slash = command.find_last_of('/');
    if (slash != std::string_view::npos) command.remove_prefix(slash + 1);
    return std::string(command);
}

}  // namespace

UserlandSession::UserlandSession(process::CommandLimits limits,
                                 std::shared_ptr<process::ToolRegistry> registry,
                                 RuntimeAdapterMap runtimeAdapters,
                                 UserlandSessionConfig config)
    : runtime_(limits, std::move(registry)),
      runtimeAdapters_(std::move(runtimeAdapters)) {
    environment_.root = std::move(config.root);
    environment_.cwd = config.cwd.empty() ? environment_.root : std::move(config.cwd);
    environment_.variables = std::move(config.environment);
}

process::CommandResult UserlandSession::run(std::string_view commandLine) {
    return runtime_.run(commandLine, environment_);
}

process::CommandResult UserlandSession::runArgv(const std::vector<std::string>& arguments,
                                                std::string_view standardInput) {
    return runtime_.runArgv(arguments, environment_, standardInput);
}

std::unique_ptr<process::RuntimeProcess> UserlandSession::createProcess(
    std::vector<std::string> arguments,
    bool terminal,
    process::TerminalSize terminalSize) {
    if (arguments.empty()) return {};
    if (terminal && (terminalSize.columns == 0 || terminalSize.rows == 0)) return {};

    const auto iterator = runtimeAdapters_.find(runtimeCommandName(arguments.front()));
    if (iterator == runtimeAdapters_.end() || iterator->second == nullptr) return {};

    process::RuntimeProcessSpec spec;
    spec.arguments = std::move(arguments);
    spec.environment = environment_;
    spec.terminal = terminal;
    spec.terminalSize = terminalSize;
    return iterator->second->createProcess(std::move(spec));
}

bool UserlandSession::supports(std::string_view command) const {
    return runtime_.supports(command);
}

std::vector<std::string> UserlandSession::supportedCommands() const {
    return runtime_.supportedCommands();
}

UserlandRuntimeHost::UserlandRuntimeHost(process::CommandLimits limits)
    : limits_(limits), registry_(std::make_shared<process::ToolRegistry>()) {}

bool UserlandRuntimeHost::installRuntime(
    const std::shared_ptr<process::RuntimeAdapter>& adapter) {
    if (adapter == nullptr) return false;
    const process::RuntimeDescriptor descriptor = adapter->descriptor();

    // Keep catalog snapshots from observing the half-installed state where the
    // synchronous tool aliases exist but the long-lived runtime catalog does not.
    std::lock_guard<std::mutex> lock(runtimeMutex_);
    if (!process::registerRuntimeAdapter(*registry_, adapter)) return false;

    std::vector<std::string> names;
    names.reserve(1 + descriptor.aliases.size());
    names.push_back(descriptor.command);
    names.insert(names.end(), descriptor.aliases.begin(), descriptor.aliases.end());
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    for (const auto& name : names) runtimeAdapters_[name] = adapter;
    return true;
}

bool UserlandRuntimeHost::installTool(std::string name,
                                      process::ToolRegistry::Handler handler,
                                      std::string description) {
    return registry_->registerTool(
        std::move(name), std::move(handler), std::move(description));
}

std::unique_ptr<UserlandSession> UserlandRuntimeHost::createSession(
    UserlandSessionConfig config) const {
    RuntimeAdapterMap runtimeSnapshot;
    {
        std::lock_guard<std::mutex> lock(runtimeMutex_);
        runtimeSnapshot = runtimeAdapters_;
    }
    return std::unique_ptr<UserlandSession>(
        new UserlandSession(limits_, registry_, std::move(runtimeSnapshot), std::move(config)));
}

}  // namespace mosaic::runtime
