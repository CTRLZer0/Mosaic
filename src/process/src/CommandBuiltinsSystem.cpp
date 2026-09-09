/*
 * Mosaic — virtual command builtins.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: identity, platform information and shell predicate commands.
 * Changelog:
 * - 2026-09-07: add generic macOS sandbox-exec compatibility wrapper.
 * - 2026-08-29: support POSIX installer `date +%s` epoch output.
 * - 2026-08-27: initial uname/id/date/test compatibility set.
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

#include <chrono>
#include <ctime>
#include <filesystem>
#include <grp.h>
#include <iomanip>
#include <pwd.h>
#include <sstream>
#include <unistd.h>

namespace mosaic::process::detail {

std::string userName() {
    if (const passwd* entry = getpwuid(getuid()); entry != nullptr && entry->pw_name != nullptr) {
        return entry->pw_name;
    }
    return "mobile";
}

std::string groupName() {
    if (const group* entry = getgrgid(getgid()); entry != nullptr && entry->gr_name != nullptr) {
        return entry->gr_name;
    }
    return std::to_string(getgid());
}

std::optional<CommandResult> runSystemBuiltin(const CommandRuntime& runtime,
                                              const std::vector<std::string>& argv,
                                              CommandEnvironment& environment,
                                              std::string_view standardInput,
                                              const std::string& name) {
    if (name == "sandbox-exec") {
        // sandbox-exec is a macOS process wrapper, not an ordinary utility.
        // iOS cannot invoke Seatbelt profiles directly, so keep the wrapper
        // semantics (profile selection + child argv) while the child remains
        // inside Mosaic's runner/VFS security boundary. This is intentionally
        // generic: any guest using /usr/bin/sandbox-exec reaches this path.
        enum class ProfileKind { None, File, Named, Inline };
        ProfileKind profileKind = ProfileKind::None;
        std::string profileValue;
        size_t index = 1;

        auto selectProfile = [&](ProfileKind kind, std::string value) -> bool {
            if (profileKind != ProfileKind::None || value.empty()) return false;
            profileKind = kind;
            profileValue = std::move(value);
            return true;
        };

        while (index < argv.size()) {
            const std::string& arg = argv[index];
            if (arg == "--") {
                ++index;
                break;
            }
            if (arg.empty() || arg.front() != '-') break;

            if (arg == "-f" || arg == "-n" || arg == "-p") {
                if (index + 1 >= argv.size())
                    return failure(kUsageError, "sandbox-exec: option requires an argument: " + arg);
                const ProfileKind kind = arg == "-f" ? ProfileKind::File
                    : arg == "-n" ? ProfileKind::Named : ProfileKind::Inline;
                if (!selectProfile(kind, argv[index + 1]))
                    return failure(kUsageError, "sandbox-exec: exactly one profile must be specified");
                index += 2;
                continue;
            }
            if (arg.size() > 2 && (arg.rfind("-f", 0) == 0 ||
                                   arg.rfind("-n", 0) == 0 ||
                                   arg.rfind("-p", 0) == 0)) {
                const ProfileKind kind = arg[1] == 'f' ? ProfileKind::File
                    : arg[1] == 'n' ? ProfileKind::Named : ProfileKind::Inline;
                if (!selectProfile(kind, arg.substr(2)))
                    return failure(kUsageError, "sandbox-exec: exactly one profile must be specified");
                ++index;
                continue;
            }
            if (arg == "-D") {
                if (index + 1 >= argv.size())
                    return failure(kUsageError, "sandbox-exec: -D requires key=value");
                if (argv[index + 1].find('=') == std::string::npos)
                    return failure(kUsageError, "sandbox-exec: invalid -D parameter");
                index += 2;
                continue;
            }
            if (arg.rfind("-D", 0) == 0 && arg.size() > 2) {
                if (arg.find('=', 2) == std::string::npos)
                    return failure(kUsageError, "sandbox-exec: invalid -D parameter");
                ++index;
                continue;
            }
            return failure(kUsageError, "sandbox-exec: unsupported option: " + arg);
        }

        if (profileKind == ProfileKind::None)
            return failure(kUsageError, "sandbox-exec: exactly one profile must be specified");
        if (index >= argv.size())
            return failure(kUsageError, "sandbox-exec: missing command");

        if (profileKind == ProfileKind::File) {
            std::string pathError;
            const auto profilePath = resolvePath(environment, profileValue, false, pathError);
            if (!profilePath.has_value())
                return failure(kIoError, "sandbox-exec: cannot read profile: " + pathError);
            const auto profile = readFileBounded(*profilePath, runtime.limits().maxInputBytes, pathError);
            if (!profile.has_value())
                return failure(kIoError, "sandbox-exec: cannot read profile: " + pathError);
        }

        CommandEnvironment childEnvironment = environment;
        childEnvironment.variables["MOSAIC_PROCESS_WRAPPER"] = "sandbox-exec";
        childEnvironment.variables["MOSAIC_PROCESS_WRAPPER_PROFILE"] =
            profileKind == ProfileKind::File ? "file" :
            profileKind == ProfileKind::Named ? "named" : "inline";
        std::vector<std::string> child(argv.begin() + static_cast<std::ptrdiff_t>(index), argv.end());
        return runtime.runArgv(child, childEnvironment, standardInput);
    }

    if (name == "uname") {
#if defined(__aarch64__) || defined(__arm64__)
        constexpr std::string_view architecture = "arm64";
#else
        constexpr std::string_view architecture = "x86_64";
#endif
        std::string value = "Darwin";
        if (argv.size() > 1) {
            if (argv[1] == "-m") value = architecture;
            else if (argv[1] == "-n") value = "Mosaic";
            else if (argv[1] == "-r") value = "Mosaic-compat";
            else if (argv[1] == "-s") value = "Darwin";
            else if (argv[1] == "-a") {
                value = "Darwin Mosaic Mosaic-compat " + std::string(architecture);
            } else return failure(kUsageError, "uname: unsupported option");
        }
        CommandResult result;
        result.stdoutText = value + "\n";
        return result;
    }
    if (name == "whoami") {
        CommandResult result;
        result.stdoutText = userName() + "\n";
        return result;
    }
    if (name == "id") {
        CommandResult result;
        if (argv.size() == 1) {
            result.stdoutText = "uid=" + std::to_string(getuid()) + "(" + userName() + ") gid=" +
                std::to_string(getgid()) + "(" + groupName() + ")\n";
        } else if (argv.size() == 2 && argv[1] == "-u") {
            result.stdoutText = std::to_string(getuid()) + "\n";
        } else if (argv.size() == 2 && argv[1] == "-g") {
            result.stdoutText = std::to_string(getgid()) + "\n";
        } else if (argv.size() == 2 && argv[1] == "-un") {
            result.stdoutText = userName() + "\n";
        } else if (argv.size() == 2 && argv[1] == "-gn") {
            result.stdoutText = groupName() + "\n";
        } else return failure(kUsageError, "id: unsupported option");
        return result;
    }
    if (name == "date") {
        const auto now = std::chrono::system_clock::now();
        const std::time_t value = std::chrono::system_clock::to_time_t(now);
        CommandResult result;
        if (argv.size() == 2 && argv[1] == "+%s") {
            result.stdoutText = std::to_string(static_cast<long long>(value)) + "\n";
            return result;
        }
        if (argv.size() != 1) return failure(kUsageError, "date: unsupported format");
        std::tm local{};
#if defined(_WIN32)
        if (localtime_s(&local, &value) != 0) {
            return failure(kIoError, "date: local time conversion failed");
        }
#else
        localtime_r(&value, &local);
#endif
        std::ostringstream stream;
        stream << std::put_time(&local, "%a %b %d %H:%M:%S %Z %Y") << '\n';
        result.stdoutText = stream.str();
        return result;
    }

    if (name == "test" || name == "[") {
        std::vector<std::string> args(argv.begin() + 1, argv.end());
        if (name == "[") {
            if (args.empty() || args.back() != "]") return failure(kUsageError, "[: missing ]");
            args.pop_back();
        }
        bool truth = false;
        if (args.empty()) truth = false;
        else if (args.size() == 1) truth = !args[0].empty();
        else if (args.size() == 2 && (args[0] == "-n" || args[0] == "-z")) {
            truth = args[0] == "-n" ? !args[1].empty() : args[1].empty();
        } else if (args.size() == 2 &&
                   (args[0] == "-e" || args[0] == "-f" || args[0] == "-d" || args[0] == "-s")) {
            std::string error;
            const auto path = resolvePath(environment, args[1], false, error);
            std::error_code ec;
            if (path.has_value()) {
                if (args[0] == "-e") truth = std::filesystem::exists(*path, ec);
                else if (args[0] == "-f") truth = std::filesystem::is_regular_file(*path, ec);
                else if (args[0] == "-d") truth = std::filesystem::is_directory(*path, ec);
                else {
                    truth = std::filesystem::is_regular_file(*path, ec) &&
                        std::filesystem::file_size(*path, ec) > 0;
                }
            }
        } else if (args.size() == 3 && (args[1] == "=" || args[1] == "!=")) {
            truth = args[1] == "=" ? args[0] == args[2] : args[0] != args[2];
        } else if (args.size() == 3) {
            const auto left = parseInteger(args[0]);
            const auto right = parseInteger(args[2]);
            if (!left.has_value() || !right.has_value()) {
                return failure(kUsageError, "test: integer expression expected");
            }
            if (args[1] == "-eq") truth = *left == *right;
            else if (args[1] == "-ne") truth = *left != *right;
            else if (args[1] == "-gt") truth = *left > *right;
            else if (args[1] == "-ge") truth = *left >= *right;
            else if (args[1] == "-lt") truth = *left < *right;
            else if (args[1] == "-le") truth = *left <= *right;
            else return failure(kUsageError, "test: unsupported expression");
        } else return failure(kUsageError, "test: unsupported expression");
        CommandResult result;
        result.exitCode = truth ? 0 : 1;
        return result;
    }

    return std::nullopt;
}

}  // namespace mosaic::process::detail
