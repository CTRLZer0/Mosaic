/*
 * Mosaic — long-lived embedded runtime process tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Session environment snapshots and ProcessTransport attachment.
 * Changelog: 2026-08-29 — initial interactive runtime process coverage.
 */
#include <mosaic/runtime/UserlandRuntime.h>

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
using mosaic::runtime::UserlandSessionConfig;

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "runtime-process test failed: " << message << '\n';
        std::abort();
    }
}

class MockInteractiveProcess final : public RuntimeProcess {
public:
    explicit MockInteractiveProcess(RuntimeProcessSpec spec) : spec_(std::move(spec)) {}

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

    void requestStop() override { stopRequested_ = true; }

    bool stopRequested() const { return stopRequested_; }

private:
    RuntimeProcessSpec spec_;
    bool stopRequested_ = false;
};

class MockRuntime final : public RuntimeAdapter {
public:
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
        return std::make_unique<MockInteractiveProcess>(std::move(spec));
    }
};

std::string flattenOutput(const std::shared_ptr<ProcessTransport>& transport) {
    std::string output;
    for (const auto& chunk : transport->takeOutput(4096)) output += chunk.data;
    return output;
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

    UserlandSessionConfig config;
    config.root = root;
    config.cwd = root;
    config.environment = {{"HOME", "/"}, {"USER", "mosaic"}};
    auto session = host.createSession(config);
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

    // Child/runtime-local state is copied from the shell session. Creating a
    // process must not consume or mutate the persistent shell cwd/environment.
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

    fs::remove_all(root, error);
    std::cout << "long-lived runtime process tests passed\n";
    return 0;
}
