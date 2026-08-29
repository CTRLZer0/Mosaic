/*
 * Mosaic — persistent userland runtime host implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Shared runtime/tool installation plus per-session cwd/environment state.
 * Changelog:
 * - 2026-08-29: initial userland host/session implementation.
 */
#include <mosaic/runtime/UserlandRuntime.h>

#include <utility>

namespace mosaic::runtime {

UserlandSession::UserlandSession(process::CommandLimits limits,
                                 std::shared_ptr<process::ToolRegistry> registry,
                                 UserlandSessionConfig config)
    : runtime_(limits, std::move(registry)) {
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
    return process::registerRuntimeAdapter(*registry_, adapter);
}

bool UserlandRuntimeHost::installTool(std::string name,
                                      process::ToolRegistry::Handler handler,
                                      std::string description) {
    return registry_->registerTool(
        std::move(name), std::move(handler), std::move(description));
}

std::unique_ptr<UserlandSession> UserlandRuntimeHost::createSession(
    UserlandSessionConfig config) const {
    return std::unique_ptr<UserlandSession>(
        new UserlandSession(limits_, registry_, std::move(config)));
}

}  // namespace mosaic::runtime
