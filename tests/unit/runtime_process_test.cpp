/*
 * Mosaic — long-lived embedded runtime process tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Session snapshots, interactive transport and generation-bound teardown.
 * Changelog:
 * - 2026-08-29: cover runner-generation invalidation and process stop propagation.
 * - 2026-08-29: initial interactive runtime process coverage.
 */
#include <mosaic/runtime/UserlandRuntime.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <utility>

namespace fs = std::filesystem;
using mosaic::core::Status;
using mosaic::process::CommandEnvironment;
using mosaic::process::CommandResult;
using mosaic::process::ProcessIOStatus;
using mosaic::process::ProcessStream;
using mosaic::process::ProcessTransport;
using mosaic::process::RuntimeAdapter;
using mosaic::process::RuntimeCapability;
using mosaic::process::RuntimeDescriptor;
using mosaic::process::RuntimeKind;
using mosaic::process::RuntimeProcess;
using mosaic::process::RuntimeProcessSpec;
using mosaic::process::TerminalSize;
using mosaic::runtime::UserlandRuntimeHost;
using mosaic::runtime::UserlandRuntimeIdentity;
using mosaic::runtime::UserlandSessionConfig;

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "runtime-process test failed: " << message << '\n';
        std::abort();
    }
}

struct MockRuntimeState {
    std::atomic<int> stopRequests{0};
};

class MockInteractiveProcess final : public RuntimeProcess {
public:
    MockInteractiveProcess(RuntimeProcessSpec spec, std::shared_ptr<MockRuntimeState> state)
        : spec_(std::move(spec)), state_(std::move(state)) {}

    Status start(const std::shared_ptr<ProcessTransport>& transport) override {
        if (transport == nullptr) {
            return Status::error(mosaic::core::StatusCode::InvalidFormat, "missing transport");
        }
        if (spec_.terminal) {
            const auto resized = transport->resize(spec_.terminalSize);
            if (resized != ProcessIOStatus::Accepted) {
                return Status::error(mosaic::core::StatusCode::InternalError, "resize failed");
            }
        }

        const auto token = spec_.environment.variables.find("TOKEN");
        std::string output = spec_.arguments.front() + ":";
        output += fs::relative(spec_.environment.cwd, spec_.environment.root).string();
        output += ":";
        output += token == spec_.environment.variables.end() ? "unset" : token->second;
        output += ":" + transport->takeStdin(64) + "\n";
        if (transport->writeOutput(ProcessStream::Stdout, output) != ProcessIOStatus::Accepted) {
            return Status::error(mosaic::core::StatusCode::InternalError, "output blocked");
        }
        transport->complete(0);
        return Status::ok();
    }

    void requestStop() override {
        state_->stopRequests.fetch_add(1, std::memory_order_relaxed);
    }

private:
    RuntimeProcessSpec spec_;
    std::shared_ptr<MockRuntimeState> state_;
};

class MockRuntime final : public RuntimeAdapter {
public:
    explicit MockRuntime(std::shared_ptr<MockRuntimeState> state =
                             std::make_shared<MockRuntimeState>())
        : state_(std::move(state)) {}

    RuntimeDescriptor descriptor() const override {
        RuntimeDescriptor descriptor;
        descriptor.kind = RuntimeKind::NodeJS;
        descriptor.command = "node";
        descriptor.aliases = {"nodejs"};
        descriptor.displayName = "Mock Node.js";
        descriptor.version = "test";
        descriptor.capabilities = RuntimeCapability::InteractiveIO |
            RuntimeCapability::Filesystem;
        return descriptor;
    }

    CommandResult invoke(const std::vector<std::string>& arguments,
                         CommandEnvironment&,
                         std::string_view) override {
        CommandResult result;
        result.stdoutText = arguments.front() + " sync\n";
        return result;
    }

    std::unique_ptr<RuntimeProcess> createProcess(RuntimeProcessSpec spec) override {
        return std::make_unique<MockInteractiveProcess>(std::move(spec), state_);
    }

private:
    std::shared_ptr<MockRuntimeState> state_;
};

std::string flattenOutput(const std::shared_ptr<ProcessTransport>& transport) {
    std::string output;
    for (const auto& chunk : transport->takeOutput(4096)) output += chunk.data;
    return output;
}

UserlandSessionConfig makeConfig(const fs::path& root) {
    UserlandSessionConfig config;
    config.root = root;
    config.cwd = root;
    config.environment = {{"HOME", "/"}, {"USER", "mosaic"}};
    return config;
}

}  // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "mosaic-runtime-process-test";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root / "workspace", error);
    require(!error, "create runtime process root");

    UserlandRuntimeHost host;
    require(host.installRuntime(std::make_shared<MockRuntime>()), "install interactive runtime");
    auto session = host.createSession(makeConfig(root));
    require(session != nullptr, "create session");

    auto result = session->run("cd workspace; export TOKEN=session-value");
    require(result.exitCode == 0, "prepare persistent session state");

    auto process = session->createProcess(
        {"/usr/bin/node", "script.js"}, true, TerminalSize{132, 43, 1320, 860});
    require(process != nullptr, "absolute runtime path resolves by basename");

    auto transport = std::make_shared<ProcessTransport>();
    require(transport->writeStdin("hello") == ProcessIOStatus::Accepted,
            "frontend can queue stdin before runtime starts");
    const Status status = process->start(transport);
    require(static_cast<bool>(status), "runtime process starts");
    require(transport->completed() && transport->exitCode().value_or(-1) == 0,
            "runtime publishes exit status");
    require(transport->terminalSize() == TerminalSize{132, 43, 1320, 860},
            "runtime receives terminal dimensions");
    require(flattenOutput(transport) == "node:workspace:session-value:hello\n",
            "runtime inherits cwd, environment and stdin snapshot");

    result = session->run("pwd; echo $TOKEN");
    require(result.exitCode == 0 && result.stdoutText == "/workspace\nsession-value\n",
            "runtime process cannot mutate parent shell state");

    auto aliasProcess = session->createProcess({"nodejs", "--version"});
    require(aliasProcess != nullptr, "runtime alias creates same process provider");
    require(session->createProcess({"python", "-V"}) == nullptr,
            "unknown runtime cannot become host process");
    require(session->createProcess({}) == nullptr, "empty argv rejected");
    require(session->createProcess({"node"}, true, TerminalSize{0, 24, 0, 0}) == nullptr,
            "invalid terminal dimensions rejected");

    auto generationState = std::make_shared<MockRuntimeState>();
    UserlandRuntimeIdentity identity;
    identity.slotIndex = 2;
    identity.generation = 41;
    identity.appGroupIdentifier = "group.dev.mosaic.runner.slot2";
    UserlandRuntimeHost generationHost(identity);
    require(generationHost.active(), "valid runner generation starts active");
    require(generationHost.identity().slotIndex == 2 &&
                generationHost.identity().generation == 41,
            "runner identity retained");
    require(generationHost.installRuntime(std::make_shared<MockRuntime>(generationState)),
            "install runtime into generation-bound host");
    auto generationSession = generationHost.createSession(makeConfig(root));
    require(generationSession != nullptr && generationSession->active(),
            "generation session active");
    auto staleProcess = generationSession->createProcess({"node", "agent.js"});
    require(staleProcess != nullptr, "create process before generation teardown");

    generationHost.invalidate();
    generationHost.invalidate();
    require(!generationHost.active() && !generationSession->active(),
            "host invalidation reaches existing sessions");
    require(generationState->stopRequests.load(std::memory_order_relaxed) == 1,
            "generation teardown requests stop exactly once");
    result = generationSession->run("echo stale");
    require(result.exitCode == 125, "stale session commands rejected");
    require(generationSession->supportedCommands().empty(),
            "stale session exposes no command catalog");
    require(generationSession->createProcess({"node", "late.js"}) == nullptr,
            "stale generation cannot create another process");
    require(generationHost.createSession(makeConfig(root)) == nullptr,
            "invalidated host cannot create sessions");
    require(!generationHost.installTool("late", [](const auto&, auto&, auto) {
                return CommandResult{};
            }),
            "invalidated host rejects new tools");

    auto staleTransport = std::make_shared<ProcessTransport>();
    const Status staleStatus = staleProcess->start(staleTransport);
    require(!static_cast<bool>(staleStatus) &&
                staleStatus.code == mosaic::core::StatusCode::IntegrityFailure,
            "process from an expired generation cannot start");

    UserlandRuntimeIdentity malformedIdentity;
    malformedIdentity.slotIndex = 1;
    malformedIdentity.generation = 7;
    UserlandRuntimeHost malformedHost(malformedIdentity);
    require(!malformedHost.active(),
            "generation-bound host without app-group identity fails closed");

    fs::remove_all(root, error);
    std::cout << "long-lived runtime process tests passed\n";
    return 0;
}
