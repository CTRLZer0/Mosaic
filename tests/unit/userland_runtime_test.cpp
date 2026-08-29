/*
 * Mosaic — persistent userland runtime host tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Session persistence/isolation, shared providers and bounded execution.
 * Changelog:
 * - 2026-08-29: initial userland host/session contract coverage.
 */
#include <mosaic/runtime/UserlandRuntime.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
using mosaic::process::CommandLimits;
using mosaic::process::CommandResult;
using mosaic::runtime::UserlandRuntimeHost;
using mosaic::runtime::UserlandSessionConfig;

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "userland-runtime test failed: " << message << '\n';
        std::abort();
    }
}

}  // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "mosaic-userland-runtime-test";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root / "workspace", error);
    require(!error, "create session root");

    UserlandRuntimeHost host;
    require(host.installTool(
                "envprobe",
                [](const auto&, auto& environment, auto) {
                    CommandResult result;
                    const auto iterator = environment.variables.find("TOKEN");
                    result.stdoutText = iterator == environment.variables.end()
                        ? "unset\n" : iterator->second + "\n";
                    return result;
                },
                "test environment probe"),
            "install shared provider");

    UserlandSessionConfig config;
    config.root = root;
    config.cwd = root;
    config.environment = {
        {"HOME", "/"},
        {"PATH", "/usr/bin:/bin"},
        {"USER", "mosaic"},
    };

    auto first = host.createSession(config);
    require(first != nullptr, "create first session");
    auto result = first->run("pwd");
    require(result.exitCode == 0 && result.stdoutText == "/\n", "session initial cwd");
    result = first->run("cd workspace; export TOKEN=alpha");
    require(result.exitCode == 0, "persistent cd and export");
    result = first->run("pwd; envprobe");
    require(result.exitCode == 0 && result.stdoutText == "/workspace\nalpha\n",
            "session persists cwd and environment");

    auto second = host.createSession(config);
    require(second != nullptr, "create second session");
    result = second->run("pwd; envprobe");
    require(result.exitCode == 0 && result.stdoutText == "/\nunset\n",
            "sessions isolate cwd and environment");

    // Sessions retain the shared registry rather than a snapshot. Providers can
    // be mounted once the runner has staged them without rebuilding sessions.
    require(host.installTool(
                "late-tool",
                [](const auto&, auto&, auto) {
                    CommandResult result;
                    result.stdoutText = "late\n";
                    return result;
                }),
            "install provider after sessions exist");
    require(first->supports("late-tool") && second->supports("late-tool"),
            "existing sessions observe newly mounted provider");
    result = first->run("late-tool");
    require(result.exitCode == 0 && result.stdoutText == "late\n",
            "late provider dispatch");

    CommandLimits limits;
    limits.maxOutputBytes = 5;
    UserlandRuntimeHost boundedHost(limits);
    require(boundedHost.installTool(
                "spam",
                [](const auto&, auto&, auto) {
                    CommandResult result;
                    result.stdoutText.assign(64, 'x');
                    return result;
                }),
            "install bounded provider");
    auto bounded = boundedHost.createSession(config);
    result = bounded->run("spam");
    require(result.outputTruncated && result.stdoutText.size() == 5,
            "host limits apply to provider output");

    fs::remove_all(root, error);
    std::cout << "userland runtime tests passed\n";
    return 0;
}
