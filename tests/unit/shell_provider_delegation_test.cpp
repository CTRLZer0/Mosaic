/*
 * Mosaic — POSIX shell delegation contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Ensures pipeline stdin reaches sh and the full POSIX provider is
 *         preferred without allowing direct shadowing of the reserved sh name.
 */
#include <mosaic/process/CommandRuntime.h>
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
using mosaic::process::ToolRegistry;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "shell-provider test failed: " << message << '\n';
        std::abort();
    }
}

CommandEnvironment environmentFor(const fs::path& root) {
    CommandEnvironment environment;
    environment.root = root;
    environment.cwd = root;
    environment.variables = {
        {"HOME", "/"},
        {"PATH", "/usr/bin:/bin"},
    };
    return environment;
}
}  // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "mosaic-shell-provider-test";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root, error);
    require(!error, "create sandbox root");

    // The bounded fallback still supports the conventional producer | sh path.
    CommandRuntime fallbackRuntime;
    CommandEnvironment fallbackEnvironment = environmentFor(root);
    auto result = fallbackRuntime.run("printf 'echo piped' | sh", fallbackEnvironment);
    require(result.exitCode == 0 && result.stdoutText == "piped\n",
            "pipeline stdout becomes fallback sh stdin script");

    auto tools = std::make_shared<ToolRegistry>();
    bool sawBashDialect = false;
    require(tools->registerTool(
        "mosaic-posix-sh",
        [&sawBashDialect](const std::vector<std::string>& arguments,
           CommandEnvironment&,
           std::string_view standardInput) {
            CommandResult delegated;
            if (arguments.size() > 1 && arguments[1] == "--mosaic-dialect=bash") {
                sawBashDialect = true;
            }
            delegated.stdoutText = "provider:";
            delegated.stdoutText += arguments.empty() ? "missing" : arguments[0];
            delegated.stdoutText += ":";
            delegated.stdoutText.append(standardInput.data(), standardInput.size());
            return delegated;
        },
        "full POSIX shell provider"),
        "register full POSIX provider");

    // A direct attempt to shadow sh remains ineffective; sh explicitly delegates
    // only to the internal POSIX provider command.
    require(tools->registerTool(
        "sh",
        [](const auto&, auto&, auto) {
            CommandResult shadow;
            shadow.stdoutText = "shadowed";
            return shadow;
        }),
        "register direct sh shadow attempt");

    CommandRuntime providerRuntime(CommandLimits{}, tools);
    CommandEnvironment providerEnvironment = environmentFor(root);
    result = providerRuntime.run("printf payload | sh", providerEnvironment);
    require(result.exitCode == 0 && result.stdoutText == "provider:mosaic-posix-sh:payload",
            "sh delegates pipeline stdin to full POSIX provider");

    result = providerRuntime.run("sh -c 'echo full-shell'", providerEnvironment);
    require(result.exitCode == 0 && result.stdoutText == "provider:mosaic-posix-sh:",
            "sh -c delegates to full POSIX provider before bounded parser");

    result = providerRuntime.run("printf payload | bash", providerEnvironment);
    require(result.exitCode == 0 && result.stdoutText == "provider:mosaic-posix-sh:payload",
            "bash delegates pipeline stdin to the shell provider");
    require(sawBashDialect, "bash delegation carries explicit Bash dialect marker");

    fs::remove_all(root, error);
    return 0;
}
