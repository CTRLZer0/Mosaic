/*
 * Mosaic — embedded userland runtime adapter contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Common adapter interface for embedded runtimes such as Node.js,
 *         CPython and Bun exposed through Mosaic's in-process command layer.
 * Changelog:
 * - 2026-08-29: expose caller-runtime context for synchronous child-tool brokers.
 * - 2026-08-29: attach a session-scoped external command broker to runtime processes.
 * - 2026-08-29: add long-lived interactive runtime process contract.
 * - 2026-08-29: make runtime capability masks safely composable.
 * - 2026-08-29: initial runtime adapter contract and capability descriptor.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/ProcessTransport.h>

namespace mosaic::process {

class ToolRegistry;
class CommandBroker;

enum class RuntimeKind : uint8_t {
    NodeJS,
    Python,
    Bun,
    Custom,
};

enum class RuntimeCapability : uint64_t {
    None = 0,
    InteractiveIO = 1ull << 0,
    Network = 1ull << 1,
    Filesystem = 1ull << 2,
    ChildTools = 1ull << 3,
    NativeExtensions = 1ull << 4,
    CocoaBridge = 1ull << 5,
};

using RuntimeCapabilities = uint64_t;

constexpr RuntimeCapabilities runtimeCapability(RuntimeCapability capability) {
    return static_cast<RuntimeCapabilities>(capability);
}
constexpr RuntimeCapabilities operator|(RuntimeCapability lhs, RuntimeCapability rhs) {
    return runtimeCapability(lhs) | runtimeCapability(rhs);
}
constexpr RuntimeCapabilities operator|(RuntimeCapabilities lhs, RuntimeCapability rhs) {
    return lhs | runtimeCapability(rhs);
}
constexpr RuntimeCapabilities operator|(RuntimeCapability lhs, RuntimeCapabilities rhs) {
    return runtimeCapability(lhs) | rhs;
}
constexpr bool runtimeHasCapability(RuntimeCapabilities capabilities,
                                    RuntimeCapability capability) {
    return (capabilities & runtimeCapability(capability)) != 0;
}

struct RuntimeDescriptor {
    RuntimeKind kind = RuntimeKind::Custom;
    std::string command;
    std::vector<std::string> aliases;
    std::string displayName;
    std::string version;
    RuntimeCapabilities capabilities = runtimeCapability(RuntimeCapability::None);
};

struct RuntimeProcessSpec {
    std::vector<std::string> arguments;
    CommandEnvironment environment;
    std::shared_ptr<CommandBroker> commandBroker;
    bool terminal = false;
    TerminalSize terminalSize{};
};

class RuntimeProcess {
public:
    virtual ~RuntimeProcess() = default;
    virtual core::Status start(const std::shared_ptr<ProcessTransport>& transport) = 0;
    virtual void requestStop() = 0;
};

class RuntimeAdapter {
public:
    virtual ~RuntimeAdapter() = default;
    virtual RuntimeDescriptor descriptor() const = 0;
    virtual CommandResult invoke(const std::vector<std::string>& arguments,
                                 CommandEnvironment& environment,
                                 std::string_view standardInput) = 0;

    /// Context-aware synchronous invocation. Existing adapters keep the old
    /// contract by default; providers that can spawn child tools override this
    /// method to derive a CommandBroker from the exact caller runtime instead
    /// of escaping to host fork/exec semantics.
    virtual CommandResult invokeWithRuntime(const CommandRuntime* callerRuntime,
                                            const std::vector<std::string>& arguments,
                                            CommandEnvironment& environment,
                                            std::string_view standardInput) {
        (void)callerRuntime;
        return invoke(arguments, environment, standardInput);
    }

    virtual std::unique_ptr<RuntimeProcess> createProcess(RuntimeProcessSpec spec) {
        (void)spec;
        return {};
    }
};

bool registerRuntimeAdapter(ToolRegistry& registry,
                            const std::shared_ptr<RuntimeAdapter>& adapter);

}  // namespace mosaic::process
