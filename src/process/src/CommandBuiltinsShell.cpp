/*
 * Mosaic — virtual command builtins.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Changelog:
 * - 2026-08-29: diagnose incomplete POSIX bootstrap instead of lexer background errors.
 * - 2026-08-29: delegate reserved `sh` to the full POSIX provider when available.
 */
#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/ToolRegistry.h>
#include "CommandRuntimeInternal.h"

#include <algorithm>
#include <filesystem>

namespace mosaic::process::detail {

std::string decodeEscapes(std::string_view input) {
    std::string output;
    for (size_t index = 0; index < input.size(); ++index) {
        if (input[index] != '\\' || index + 1 >= input.size()) {
            output.push_back(input[index]);
            continue;
        }
        switch (input[++index]) {
            case 'n': output.push_back('\n'); break;
            case 'r': output.push_back('\r'); break;
            case 't': output.push_back('\t'); break;
            case '\\': output.push_back('\\'); break;
            default:
                output.push_back('\\');
                output.push_back(input[index]);
                break;
        }
    }
    return output;
}

namespace {

CommandResult clarifyMissingPOSIXProvider(CommandResult result) {
    if (result.exitCode != kUsageError) return result;
    static constexpr std::string_view parserLimitMessages[] = {
        "background execution is not supported",
        "command substitution is not supported",
    };
    for (const auto message : parserLimitMessages) {
        if (result.stderrText.find(message) == std::string::npos) continue;
        return failure(126,
            "sh: full POSIX shell provider is unavailable; Mosaic bootstrap is incomplete");
    }
    return result;
}

}  // namespace

std::optional<CommandResult> runShellBuiltin(const CommandRuntime& runtime, const std::vector<std::string>& argv,
                                         CommandEnvironment& environment, std::string_view standardInput,
                                         const std::string& name) {
    if (name == "sh" || name == "bash" || name == "zsh") {
        // `sh` remains a reserved Mosaic builtin so third-party packages cannot
        // shadow it directly. The official POSIX shell provider is registered
        // under a distinct command and is explicitly delegated to here. This
        // preserves builtin precedence while allowing real POSIX scripts
        // (functions, case/while/if, substitutions, etc.) once that provider is
        // ACTIVE. bash/zsh keep the bounded compatibility parser because the
        // provider intentionally implements POSIX sh rather than pretending to
        // implement Bash or Zsh extensions.
        bool fullPOSIXAvailable = false;
        if (name == "sh") {
            const auto registry = runtime.toolRegistry();
            fullPOSIXAvailable = registry != nullptr && registry->supports("mosaic-posix-sh");
            if (fullPOSIXAvailable) {
                std::vector<std::string> delegated = argv;
                delegated[0] = "mosaic-posix-sh";
                return registry->run("mosaic-posix-sh", delegated, environment,
                                     standardInput, &runtime);
            }
        }
        auto runFallback = [&](std::string_view script) {
            CommandResult result = runtime.run(script, environment);
            return name == "sh" && !fullPOSIXAvailable
                ? clarifyMissingPOSIXProvider(std::move(result)) : result;
        };
        if (argv.size() == 3 && argv[1] == "-c") return runFallback(argv[2]);
        if (argv.size() == 1 && !standardInput.empty()) {
            // Tiny scripts can still run on the bounded compatibility parser in
            // degraded builds. Full shell grammar is never approximated here:
            // unsupported syntax is reported as a missing bootstrap provider.
            if (standardInput.size() > runtime.limits().maxCommandBytes) {
                return failure(kLimitError, name + ": script exceeds configured command limit");
            }
            return runFallback(standardInput);
        }
        if (argv.size() == 2) {
            std::string error;
            const auto scriptPath = resolvePath(environment, argv[1], false, error);
            if (!scriptPath.has_value()) return failure(1, name + ": " + error);
            const auto script = readFileBounded(*scriptPath, runtime.limits().maxCommandBytes, error);
            if (!script.has_value()) return failure(1, name + ": " + error);
            return runFallback(*script);
        }
        return failure(kUsageError, name + ": expected -c <command>, script path, or stdin script");
    }
    if (name == "true") return CommandResult{};
    if (name == "false") { CommandResult result; result.exitCode = 1; return result; }
    if (name == "echo") {
        bool newline = true;
        size_t start = 1;
        if (start < argv.size() && argv[start] == "-n") { newline = false; ++start; }
        CommandResult result;
        for (size_t index = start; index < argv.size(); ++index) {
            if (index != start) result.stdoutText.push_back(' ');
            result.stdoutText += argv[index];
        }
        if (newline) result.stdoutText.push_back('\n');
        return result;
    }
    if (name == "printf") {
        if (argv.size() < 2) return CommandResult{};
        CommandResult result;
        const std::string format = decodeEscapes(argv[1]);
        size_t argument = 2;
        for (size_t index = 0; index < format.size(); ++index) {
            if (format[index] != '%' || index + 1 >= format.size()) {
                result.stdoutText.push_back(format[index]);
                continue;
            }
            const char specifier = format[++index];
            if (specifier == '%') { result.stdoutText.push_back('%'); continue; }
            const std::string value = argument < argv.size() ? argv[argument++] : std::string{};
            if (specifier == 's') result.stdoutText += value;
            else if (specifier == 'd' || specifier == 'i') {
                const auto parsed = parseInteger(value);
                result.stdoutText += std::to_string(parsed.value_or(0));
            } else if (specifier == 'c') {
                if (!value.empty()) result.stdoutText.push_back(value.front());
            } else {
                return failure(kUsageError, "printf: unsupported format specifier");
            }
        }
        return result;
    }
    if (name == "pwd") {
        std::string error;
        const auto normalized = normalizedEnvironment(environment, error);
        if (!normalized.has_value()) return failure(kIoError, "pwd: " + error);
        CommandResult result;
        result.stdoutText = guestPathFor(environment, normalized->cwd) + "\n";
        return result;
    }
    if (name == "cd") {
        if (argv.size() > 2) return failure(kUsageError, "cd: too many arguments");
        std::string target;
        if (argv.size() == 2) target = argv[1];
        else if (const auto home = environment.variables.find("HOME"); home != environment.variables.end()) target = home->second;
        else target = "/";
        std::string error;
        const auto resolved = resolvePath(environment, target, false, error);
        std::error_code ec;
        if (!resolved.has_value() || !std::filesystem::is_directory(*resolved, ec) || ec) {
            return failure(1, "cd: " + (error.empty() ? target + ": not a directory" : error));
        }
        environment.cwd = *resolved;
        environment.variables["PWD"] = guestPathFor(environment, *resolved);
        return CommandResult{};
    }
    if (name == "env" || name == "printenv") {
        CommandEnvironment local = environment;
        size_t index = 1;
        if (name == "env") {
            while (index < argv.size()) {
                const auto separator = argv[index].find('=');
                if (separator == std::string::npos) break;
                const auto key = argv[index].substr(0, separator);
                if (!validVariableName(key)) return failure(kUsageError, "env: invalid variable name");
                local.variables[key] = argv[index].substr(separator + 1);
                ++index;
            }
            if (index < argv.size()) {
                std::vector<std::string> child(argv.begin() + static_cast<std::ptrdiff_t>(index), argv.end());
                return runtime.runArgv(child, local, standardInput);
            }
        } else if (argv.size() > 1) {
            CommandResult result;
            for (size_t item = 1; item < argv.size(); ++item) {
                const auto found = local.variables.find(argv[item]);
                if (found == local.variables.end()) result.exitCode = 1;
                else result.stdoutText += found->second + "\n";
            }
            return result;
        }
        std::vector<std::pair<std::string, std::string>> variables(local.variables.begin(), local.variables.end());
        std::sort(variables.begin(), variables.end());
        CommandResult result;
        for (const auto& [key, value] : variables) result.stdoutText += key + "=" + value + "\n";
        return result;
    }
    if (name == "export" || name == "unset") {
        if (argv.size() < 2) return CommandResult{};
        for (size_t index = 1; index < argv.size(); ++index) {
            if (name == "unset") {
                if (!validVariableName(argv[index])) return failure(kUsageError, "unset: invalid variable name");
                environment.variables.erase(argv[index]);
                continue;
            }
            const auto separator = argv[index].find('=');
            const std::string key = separator == std::string::npos ? argv[index] : argv[index].substr(0, separator);
            if (!validVariableName(key)) return failure(kUsageError, "export: invalid variable name");
            if (separator != std::string::npos) environment.variables[key] = argv[index].substr(separator + 1);
            else if (!environment.variables.contains(key)) environment.variables[key] = {};
        }
        return CommandResult{};
    }
    if (name == "command" || name == "type" || name == "which") {
        if (argv.size() < 2) return failure(kUsageError, name + ": missing command name");
        CommandResult result;
        for (size_t index = 1; index < argv.size(); ++index) {
            std::string pathError;
            const auto executable = resolveExecutable(environment, argv[index], pathError);
            if (!runtime.supports(argv[index]) && !executable.has_value()) {
                result.exitCode = 1;
                if (name == "type") result.stderrText += argv[index] + ": not found\n";
                continue;
            }
            const std::string bare = commandName(argv[index]);
            if (executable.has_value() && !runtime.supports(argv[index])) {
                const std::string guest = guestPathFor(environment, *executable);
                if (name == "type") result.stdoutText += bare + " is " + guest + "\n";
                else result.stdoutText += guest + "\n";
            } else if (name == "type") {
                result.stdoutText += bare + " is a Mosaic builtin or registered tool\n";
            } else {
                result.stdoutText += "/usr/bin/" + bare + "\n";
            }
        }
        return result;
    }
    if (name == "basename" || name == "dirname") {
        if (argv.size() != 2) return failure(kUsageError, name + ": expected one path");
        std::filesystem::path path(argv[1]);
        CommandResult result;
        result.stdoutText = (name == "basename" ? path.filename().string() : path.parent_path().string()) + "\n";
        if (name == "dirname" && result.stdoutText == "\n") result.stdoutText = ".\n";
        return result;
    }
    return std::nullopt;
}

}  // namespace mosaic::process::detail
