/*
 * Mosaic — virtual command builtins.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: builtin dispatch and command-scoped environment assignments.
 * Changelog:
 * - 2026-08-29: prefer safe in-process archive extraction for supported tar modes.
 * - 2026-08-29: allow broker-backed command -v/-V lookup for multiple names.
 * - 2026-08-29: preserve caller-runtime context for registered child-capable tools.
 * - 2026-08-29: resolve installed PATH scripts after builtins/runtime providers.
 * - 2026-08-29: dispatch unknown builtins through the registered tool layer.
 * - 2026-08-27: initial dispatcher; execute `command` instead of resolving it only.
 */
#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/ToolRegistry.h>
#include "CommandRuntimeInternal.h"

namespace mosaic::process::detail {

CommandResult runBuiltin(const CommandRuntime& runtime, const std::vector<std::string>& argv,
                         CommandEnvironment& environment, std::string_view standardInput) {
    if (argv.empty()) return failure(kUsageError, "empty command");

    size_t firstCommand = 0;
    CommandEnvironment assignedEnvironment = environment;
    while (firstCommand < argv.size()) {
        const auto separator = argv[firstCommand].find('=');
        if (separator == std::string::npos) break;
        const std::string key = argv[firstCommand].substr(0, separator);
        if (!validVariableName(key)) break;
        assignedEnvironment.variables[key] = argv[firstCommand].substr(separator + 1);
        ++firstCommand;
    }
    if (firstCommand != 0) {
        if (firstCommand == argv.size()) {
            environment.variables = std::move(assignedEnvironment.variables);
            return {};
        }
        std::vector<std::string> child(argv.begin() + static_cast<std::ptrdiff_t>(firstCommand),
                                       argv.end());
        return runtime.runArgv(child, assignedEnvironment, standardInput);
    }

    const std::string name = commandName(argv[0]);
    if (name == "command") {
        if (argv.size() < 2) return failure(kUsageError, "command: missing command name");
        if (argv[1] == "-v" || argv[1] == "-V") {
            if (argv.size() < 3) return failure(kUsageError, "command: missing name after -v/-V");
            CommandResult result;
            for (size_t index = 2; index < argv.size(); ++index) {
                std::string pathError;
                const bool supported = runtime.supports(argv[index]);
                const auto executable = resolveExecutable(environment, argv[index], pathError);
                if (!supported && !executable.has_value()) {
                    result.exitCode = 1;
                    continue;
                }
                const std::string bare = commandName(argv[index]);
                if (argv[1] == "-V") {
                    if (executable.has_value() && !supported) {
                        result.stdoutText += bare + " is " + guestPathFor(environment, *executable) + "\n";
                    } else {
                        result.stdoutText += bare + " is a Mosaic builtin or registered tool\n";
                    }
                } else if (executable.has_value() && !supported) {
                    result.stdoutText += guestPathFor(environment, *executable) + "\n";
                } else {
                    result.stdoutText += "/usr/bin/" + bare + "\n";
                }
            }
            return result;
        }
        std::vector<std::string> child(argv.begin() + 1, argv.end());
        return runtime.runArgv(child, environment, standardInput);
    }

    if (auto result = runShellBuiltin(runtime, argv, environment, standardInput, name);
        result.has_value()) return *result;
    if (auto result = runSystemBuiltin(runtime, argv, environment, standardInput, name);
        result.has_value()) return *result;
    if (auto result = runReadBuiltin(runtime, argv, environment, standardInput, name);
        result.has_value()) return *result;
    if (auto result = runTextBuiltin(runtime, argv, environment, standardInput, name);
        result.has_value()) return *result;
    if (auto result = runWriteBuiltin(runtime, argv, environment, standardInput, name);
        result.has_value()) return *result;
    if (auto result = runArchiveBuiltin(runtime, argv, environment, standardInput, name);
        result.has_value()) return *result;

    if (const auto tools = runtime.toolRegistry(); tools != nullptr && tools->supports(name)) {
        return tools->run(name, argv, environment, standardInput, &runtime);
    }

    if (auto result = runPathExecutable(runtime, argv, environment, standardInput);
        result.has_value()) return *result;

    return failure(kNotFound, name + ": command not found");
}

}  // namespace mosaic::process::detail
