/*
 * Mosaic — embedded runtime adapter tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Runtime descriptor, aliases, capability flags, caller context and
 *         atomic tool registration contracts for embedded userland runtimes.
 * Changelog:
 * - 2026-08-29: verify ToolRegistry preserves caller-runtime context.
 * - 2026-08-29: initial runtime adapter contract coverage.
 */
#include <mosaic/process/RuntimeAdapter.h>
#include <mosaic/process/ToolRegistry.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

namespace fs = std::filesystem;
using mosaic::process::CommandEnvironment;
using mosaic::process::CommandLimits;
using mosaic::process::CommandResult;
using mosaic::process::CommandRuntime;
using mosaic::process::RuntimeAdapter;
using mosaic::process::RuntimeCapability;
using mosaic::process::RuntimeDescriptor;
using mosaic::process::RuntimeKind;
using mosaic::process::ToolRegistry;
using mosaic::process::registerRuntimeAdapter;
using mosaic::process::runtimeHasCapability;

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "runtime-adapter test failed: " << message << '\n';
        std::abort();
    }
}

class MockNodeRuntime final : public RuntimeAdapter {
public:
    RuntimeDescriptor descriptor() const override {
        RuntimeDescriptor descriptor;
        descriptor.kind = RuntimeKind::NodeJS;
        descriptor.command = "node";
        descriptor.aliases = {"nodejs"};
        descriptor.displayName = "Embedded Node.js";
        descriptor.version = "test";
        descriptor.capabilities = RuntimeCapability::InteractiveIO |
            RuntimeCapability::Network |
            RuntimeCapability::Filesystem |
            RuntimeCapability::ChildTools;
        return descriptor;
    }

    CommandResult invoke(const std::vector<std::string>& arguments,
                         CommandEnvironment& environment,
                         std::string_view standardInput) override {
        return invokeImpl(arguments, environment, standardInput);
    }

    CommandResult invokeWithRuntime(const CommandRuntime* callerRuntime,
                                    const std::vector<std::string>& arguments,
                                    CommandEnvironment& environment,
                                    std::string_view standardInput) override {
        sawCallerRuntime = callerRuntime != nullptr;
        return invokeImpl(arguments, environment, standardInput);
    }

    int invocations = 0;
    bool sawCallerRuntime = false;

private:
    CommandResult invokeImpl(const std::vector<std::string>& arguments,
                             CommandEnvironment& environment,
                             std::string_view standardInput) {
        ++invocations;
        CommandResult result;
        result.stdoutText = arguments.front() + ":" + std::to_string(arguments.size()) + ":";
        result.stdoutText += environment.variables.at("USER") + ":";
        result.stdoutText += std::string(standardInput);
        return result;
    }
};

class CollidingRuntime final : public RuntimeAdapter {
public:
    RuntimeDescriptor descriptor() const override {
        RuntimeDescriptor descriptor;
        descriptor.kind = RuntimeKind::Python;
        descriptor.command = "python";
        descriptor.aliases = {"py", "python3"};
        descriptor.displayName = "Embedded CPython";
        return descriptor;
    }

    CommandResult invoke(const std::vector<std::string>&,
                         CommandEnvironment&,
                         std::string_view) override {
        return {};
    }
};

}  // namespace

int main() {
    auto registry = std::make_shared<ToolRegistry>();
    auto node = std::make_shared<MockNodeRuntime>();
    require(registerRuntimeAdapter(*registry, node), "register runtime and aliases");
    require(registry->supports("node"), "primary runtime command registered");
    require(registry->supports("nodejs"), "runtime alias registered");

    const RuntimeDescriptor descriptor = node->descriptor();
    require(descriptor.kind == RuntimeKind::NodeJS, "runtime kind retained");
    require(runtimeHasCapability(descriptor.capabilities, RuntimeCapability::InteractiveIO),
            "interactive capability retained");
    require(runtimeHasCapability(descriptor.capabilities, RuntimeCapability::ChildTools),
            "child-tools capability retained");
    require(!runtimeHasCapability(descriptor.capabilities, RuntimeCapability::CocoaBridge),
            "unset capability remains disabled");

    const fs::path root = fs::temp_directory_path() / "mosaic-runtime-adapter-test";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root / "workspace", error);
    require(!error, "create runtime test root");

    CommandEnvironment environment;
    environment.root = root;
    environment.cwd = root / "workspace";
    environment.variables = {{"USER", "mosaic"}};

    CommandRuntime runtime(CommandLimits{}, registry);
    auto result = runtime.run("printf input | node script.js", environment);
    require(result.exitCode == 0 && result.stdoutText == "node:2:mosaic:input",
            "primary runtime command invokes adapter");
    require(node->sawCallerRuntime,
            "registered runtime receives exact caller CommandRuntime context");
    node->sawCallerRuntime = false;

    result = runtime.run("nodejs --version", environment);
    require(result.exitCode == 0 && result.stdoutText == "nodejs:2:mosaic:",
            "runtime alias invokes same adapter");
    require(node->sawCallerRuntime, "runtime alias preserves caller context");
    require(node->invocations == 2, "adapter lifetime shared across aliases");

    ToolRegistry collisionRegistry;
    require(collisionRegistry.registerTool(
                "python3", [](const auto&, auto&, auto) { return CommandResult{}; }),
            "install collision sentinel");
    require(!registerRuntimeAdapter(collisionRegistry, std::make_shared<CollidingRuntime>()),
            "runtime registration fails atomically on alias collision");
    require(!collisionRegistry.supports("python"), "primary command rolled back after collision");
    require(!collisionRegistry.supports("py"), "earlier alias rolled back after collision");
    require(collisionRegistry.supports("python3"), "pre-existing colliding tool preserved");

    fs::remove_all(root, error);
    std::cout << "runtime adapter tests passed\n";
    return 0;
}
