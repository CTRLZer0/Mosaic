/*
 * Mosaic — virtual command builtins.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: identity, platform information and shell predicate commands.
 * Changelog:
 * - 2026-08-30: compare AppExtensionProcess with the existing NSExtension runner path.
 * - 2026-08-30: expose opt-in AppExtensionProcess benchmark through a weak host bridge.
 * - 2026-08-29: support POSIX installer `date +%s` epoch output.
 * - 2026-08-27: initial uname/id/date/test compatibility set.
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <grp.h>
#include <iomanip>
#include <pwd.h>
#include <sys/utsname.h>
#include <sstream>
#include <unistd.h>

#if defined(__APPLE__) && defined(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS)
extern "C" bool MOSAICExperimentalExtensionProcessAvailable(void)
    __attribute__((weak_import));
extern "C" char* MOSAICExperimentalExtensionProcessBenchmark(int32_t warmIterations)
    __attribute__((weak_import));
extern "C" char* MOSAICExperimentalLegacyRunnerBenchmark(int32_t iterations)
    __attribute__((weak_import));
#endif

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
    (void)runtime;
    (void)standardInput;
    if (name == "mosaic-procbench") {
        int iterations = 32;
        if (argv.size() > 2) {
            return failure(kUsageError, "mosaic-procbench: expected optional warm-iteration count");
        }
        if (argv.size() == 2) {
            const auto parsed = parseInteger(argv[1]);
            if (!parsed.has_value() || *parsed < 1 || *parsed > 1000) {
                return failure(kUsageError, "mosaic-procbench: iterations must be between 1 and 1000");
            }
            iterations = static_cast<int>(*parsed);
        }
#if defined(__APPLE__) && defined(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS)
        if (MOSAICExperimentalExtensionProcessAvailable == nullptr ||
            MOSAICExperimentalExtensionProcessBenchmark == nullptr ||
            !MOSAICExperimentalExtensionProcessAvailable()) {
            return failure(69,
                "mosaic-procbench: ExtensionFoundation backend unavailable; "
                "requires an experimental iOS 26 build");
        }

        CommandResult result;
        char* extensionReport = MOSAICExperimentalExtensionProcessBenchmark(iterations);
        if (extensionReport == nullptr) {
            return failure(kIoError, "mosaic-procbench: ExtensionFoundation benchmark returned no report");
        }
        result.stdoutText.assign(extensionReport);
        std::free(extensionReport);

        // The legacy path performs a real no-op guest launch, which is much
        // more expensive than an XPC ping. Bound it independently so a user
        // asking for hundreds of warm XPC samples does not launch hundreds of
        // extension generations just for comparison.
        if (MOSAICExperimentalLegacyRunnerBenchmark != nullptr) {
            result.stdoutText.push_back('\n');
            const int legacyIterations = std::min(iterations, 8);
            char* legacyReport = MOSAICExperimentalLegacyRunnerBenchmark(legacyIterations);
            if (legacyReport != nullptr) {
                result.stdoutText.append(legacyReport);
                std::free(legacyReport);
            } else {
                result.stdoutText += "NSExtension runner benchmark returned no report.\n";
            }
        }
        if (result.stdoutText.find(" benchmark failed:") != std::string::npos) {
            result.exitCode = 1;
        }
        return result;
#else
        return failure(69,
            "mosaic-procbench: experimental ExtensionFoundation backend is disabled in this build");
#endif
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
        if (argv.size() == 1) {
            CommandResult result;
            result.stdoutText = userName() + "\n";
            return result;
        }
        if (argv.size() != 2 || (argv[1] != "-a" && argv[1] != "--all" && argv[1] != "--full")) {
            return failure(kUsageError, "whoami: expected --all for the Mosaic system report");
        }
        struct utsname systemInfo{};
        const bool unameAvailable = ::uname(&systemInfo) == 0;
        const std::string machine = unameAvailable && systemInfo.machine[0] != '\0'
            ? systemInfo.machine : "unknown";
        const std::string kernel = unameAvailable && systemInfo.release[0] != '\0'
            ? systemInfo.release : "unknown";
        CommandResult result;
        result.stdoutText =
            "       _\n"
            "      / \\\n"
            "     /___\\    Mosaic\n"
            "    | .-. |    iPadOS / iOS\n"
            "    | | | |\n"
            "    |_|_|_|\n"
            "\n"
            "User:         " + userName() + "\n";
        result.stdoutText += "UID:          " + std::to_string(getuid()) + "\n";
        result.stdoutText += "GID:          " + std::to_string(getgid()) + "\n";
        result.stdoutText += "OS:           iPadOS / iOS (Mosaic)\n";
        result.stdoutText += "Kernel:       " + kernel + "\n";
        result.stdoutText += "Architecture: " + machine + "\n";
        if (const auto found = environment.variables.find("PWD"); found != environment.variables.end()) {
            result.stdoutText += "Directory:    " + found->second + "\n";
        }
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
        localtime_r(&value, &local);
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
