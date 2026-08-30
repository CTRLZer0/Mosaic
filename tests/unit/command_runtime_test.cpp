/*
 * Mosaic — virtual command runtime tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: shell semantics, sandboxing, extensible userland tools and libSystem
 *         bridge smoke coverage.
 * Changelog:
 * - 2026-08-29: cover registered in-process tools and runtime isolation.
 * - 2026-08-27: initial virtual CLI contract suite.
 */
#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/CommandRuntimeC.h>
#include <mosaic/process/ToolRegistry.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

#if !defined(_WIN32)
#include <sys/wait.h>
#endif

namespace fs = std::filesystem;
using mosaic::process::CommandEnvironment;
using mosaic::process::CommandLimits;
using mosaic::process::CommandResult;
using mosaic::process::CommandRuntime;
using mosaic::process::ToolRegistry;

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "command-runtime test failed: " << message << '\n';
        std::abort();
    }
}

CommandEnvironment makeEnvironment(const fs::path& root) {
    CommandEnvironment environment;
    environment.root = root;
    environment.cwd = root / "workspace";
    environment.variables = {
        {"HOME", "/"},
        {"PATH", "/usr/bin:/bin"},
        {"USER", "mosaic"},
    };
    return environment;
}

std::string readPipe(FILE* pipe) {
    std::string output;
    char buffer[128]{};
    while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) output += buffer;
    return output;
}

}  // namespace

int main() {
    const fs::path originalCwd = fs::current_path();
    const fs::path root = fs::temp_directory_path() / "mosaic-command-runtime-test";
    const fs::path outside = fs::temp_directory_path() / "mosaic-command-runtime-outside";
    std::error_code error;
    fs::remove_all(root, error);
    fs::remove_all(outside, error);
    fs::create_directories(root / "workspace", error);
    fs::create_directories(outside, error);
    require(!error, "create test directories");

    CommandRuntime runtime;
    CommandEnvironment environment = makeEnvironment(root);
    require(runtime.supportedCommands().size() >= 41, "builtin command coverage");
    require(runtime.supports("/bin/sh"), "basename lookup for absolute command path");
    require(!runtime.supports("git"), "unknown tools do not silently escape to host");

    auto result = runtime.run("echo hello", environment);
    require(result.exitCode == 0 && result.stdoutText == "hello\n", "echo");

    result = runtime.run("printf '%s:%d\\n' answer 42", environment);
    require(result.exitCode == 0 && result.stdoutText == "answer:42\n", "printf");

    result = runtime.run("whoami", environment);
    require(result.exitCode == 0 && !result.stdoutText.empty(), "whoami identity");
    result = runtime.run("whoami --all", environment);
    require(result.exitCode == 0 && result.stdoutText.find("iPadOS / iOS") != std::string::npos &&
                result.stdoutText.find("Architecture:") != std::string::npos,
            "whoami Mosaic system report");

    result = runtime.run("export NAME=Mosaic; echo \"$NAME runtime\"", environment);
    require(result.exitCode == 0 && result.stdoutText == "Mosaic runtime\n",
            "deferred variable expansion across commands");

    result = runtime.run("false && echo no; true || echo no; false || echo yes", environment);
    require(result.exitCode == 0 && result.stdoutText == "yes\n", "conditional execution");

    result = runtime.run("command echo delegated", environment);
    require(result.exitCode == 0 && result.stdoutText == "delegated\n", "command builtin execution");

    result = runtime.run(
        "mkdir -p data/logs && "
        "printf 'z\\nerror b\\nerror a\\nerror a\\n' > data/input.txt && "
        "cat data/input.txt | grep error | sort | uniq > data/logs/errors.txt && "
        "wc -l data/logs/errors.txt",
        environment);
    require(result.exitCode == 0 && result.stdoutText == "2\n",
            "pipeline and redirection chain");

    result = runtime.run("cat data/logs/errors.txt", environment);
    require(result.stdoutText == "error a\nerror b\n", "pipeline output persistence");

    result = runtime.run("sh -c 'echo nested | wc -w'", environment);
    require(result.exitCode == 0 && result.stdoutText == "1\n", "sh -c");

    result = runtime.run("touch move-me && cp move-me copied && mv copied moved && test -f moved",
                         environment);
    require(result.exitCode == 0, "filesystem mutation builtins");

    result = runtime.run("rm -rf /", environment);
    require(result.exitCode != 0, "sandbox root deletion rejected");
    require(fs::exists(root), "sandbox root survives rm -rf /");

    std::ofstream(outside / "secret.txt") << "secret";
    error.clear();
    fs::create_directory_symlink(outside, root / "workspace" / "escape", error);
    if (!error) {
        result = runtime.run("cat escape/secret.txt", environment);
        require(result.exitCode != 0, "symlink escape rejected");
    }

    result = runtime.run("git status", environment);
    require(result.exitCode == 127, "unknown command returns shell-compatible 127");

    // Extensible userland tools run in-process under the exact same virtual
    // environment and pipeline semantics. This is the adapter point used by
    // future Node.js, Python, Bun, curl and git implementations.
    auto tools = std::make_shared<ToolRegistry>();
    require(tools->registerTool(
                "node",
                [](const std::vector<std::string>& arguments,
                   CommandEnvironment& childEnvironment,
                   std::string_view standardInput) {
                    CommandResult toolResult;
                    const auto marker = childEnvironment.variables.find("MOSAIC_RUNTIME_TEST");
                    toolResult.stdoutText = marker == childEnvironment.variables.end()
                        ? "unset" : marker->second;
                    toolResult.stdoutText += ":" + std::to_string(arguments.size());
                    toolResult.stdoutText += ":" + std::string(standardInput);
                    return toolResult;
                },
                "embedded Node.js runtime adapter"),
            "register node adapter");
    require(!tools->registerTool("node", [](const auto&, auto&, auto) { return CommandResult{}; }),
            "duplicate tool registration rejected");
    require(!tools->registerTool("bad/name", [](const auto&, auto&, auto) { return CommandResult{}; }),
            "path-like tool names rejected");
    require(tools->supports("/usr/bin/node"), "tool registry normalizes absolute lookup");

    CommandRuntime userlandRuntime(CommandLimits{}, tools);
    CommandEnvironment userlandEnvironment = makeEnvironment(root);
    require(userlandRuntime.supports("node"), "registered runtime exposed through supports");
    require(userlandRuntime.supports("/usr/bin/node"), "registered runtime supports path lookup");
    require(userlandRuntime.supportedCommands().size() >= runtime.supportedCommands().size() + 1,
            "registered runtime appears in command inventory");

    result = userlandRuntime.run("printf payload | MOSAIC_RUNTIME_TEST=isolated node script.js",
                                 userlandEnvironment);
    require(result.exitCode == 0 && result.stdoutText == "isolated:2:payload",
            "registered runtime receives argv, scoped environment and stdin");
    require(userlandEnvironment.variables.find("MOSAIC_RUNTIME_TEST") ==
                userlandEnvironment.variables.end(),
            "command-scoped environment does not leak from registered runtime");

    result = userlandRuntime.run("command -v node", userlandEnvironment);
    require(result.exitCode == 0 && result.stdoutText == "/usr/bin/node\n",
            "registered runtime participates in command lookup");

    require(tools->registerTool(
                "explode",
                [](const auto&, auto&, auto) -> CommandResult {
                    throw std::runtime_error("adapter crash");
                }),
            "register throwing adapter");
    result = userlandRuntime.run("explode", userlandEnvironment);
    require(result.exitCode == 70 && result.stderrText.find("adapter crash") != std::string::npos,
            "runtime adapter exceptions are contained");

    // Builtins remain authoritative even if an adapter tries to shadow them.
    require(tools->registerTool(
                "echo",
                [](const auto&, auto&, auto) {
                    CommandResult toolResult;
                    toolResult.stdoutText = "shadowed\n";
                    return toolResult;
                }),
            "register builtin shadow attempt");
    result = userlandRuntime.run("echo builtin", userlandEnvironment);
    require(result.exitCode == 0 && result.stdoutText == "builtin\n",
            "registered tools cannot shadow core builtins");

    CommandLimits smallLimits;
    smallLimits.maxOutputBytes = 4;
    CommandRuntime cappedRuntime(smallLimits);
    CommandEnvironment cappedEnvironment = makeEnvironment(root);
    result = cappedRuntime.run("echo 123456789", cappedEnvironment);
    require(result.outputTruncated && result.stdoutText.size() == 4,
            "output limit truncates bounded result");

    auto noisyTools = std::make_shared<ToolRegistry>();
    require(noisyTools->registerTool(
                "spam",
                [](const auto&, auto&, auto) {
                    CommandResult toolResult;
                    toolResult.stdoutText.assign(128, 'x');
                    return toolResult;
                }),
            "register noisy tool");
    CommandRuntime boundedUserland(smallLimits, noisyTools);
    CommandEnvironment boundedUserlandEnvironment = makeEnvironment(root);
    result = boundedUserland.run("spam", boundedUserlandEnvironment);
    require(result.outputTruncated && result.stdoutText.size() == 4,
            "registered tool output uses command runtime limits");

    // Validate the exact C ABI consumed by MosaicSys. The bridge deliberately
    // creates a fresh child environment for every invocation, matching
    // system()/popen() instead of behaving like a persistent terminal session.
    fs::current_path(root / "workspace");
#if defined(_WIN32)
    _putenv_s("MOSAIC_CLI_ROOT", root.string().c_str());
#else
    setenv("MOSAIC_CLI_ROOT", root.string().c_str(), 1);
#endif
    require(mosaic_command_system("true") == 0, "virtual system status");
    require(mosaic_command_system("mkdir -p bridge-cd") == 0, "bridge filesystem command");
    require(mosaic_command_system("cd bridge-cd") == 0, "bridge child cd");

    FILE* pipe = mosaic_command_popen("pwd", "r");
    require(pipe != nullptr, "virtual popen creates read stream");
    require(readPipe(pipe) == "/workspace\n", "system child cwd does not leak to next child");
    int closeStatus = mosaic_command_pclose(pipe);
#if !defined(_WIN32)
    require(WIFEXITED(closeStatus) && WEXITSTATUS(closeStatus) == 0, "virtual pclose status");
#else
    require(closeStatus == 0, "virtual pclose status");
#endif

#if defined(_WIN32)
    _putenv_s("MOSAIC_BRIDGE_REFRESH", "fresh");
#else
    setenv("MOSAIC_BRIDGE_REFRESH", "fresh", 1);
#endif
    pipe = mosaic_command_popen("echo $MOSAIC_BRIDGE_REFRESH", "r");
    require(pipe != nullptr, "second virtual popen");
    require(readPipe(pipe) == "fresh\n", "child environment refreshes from parent process");
    closeStatus = mosaic_command_pclose(pipe);
#if !defined(_WIN32)
    require(WIFEXITED(closeStatus) && WEXITSTATUS(closeStatus) == 0,
            "second virtual pclose status");
#else
    require(closeStatus == 0, "second virtual pclose status");
#endif
    require(mosaic_command_popen("echo no", "w") == nullptr, "write-mode popen rejected");

    fs::current_path(originalCwd);
    fs::remove_all(root, error);
    fs::remove_all(outside, error);
    std::cout << "virtual command runtime tests passed\n";
    return 0;
}
