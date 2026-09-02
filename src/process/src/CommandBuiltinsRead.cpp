/*
 * Mosaic — virtual command builtins.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: bounded filesystem-reading commands used by the virtual CLI runtime.
 * Changelog: 2026-08-27 — initial ls/cat/readlink/realpath/stat compatibility set.
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

#include <algorithm>
#include <filesystem>

namespace mosaic::process::detail {

std::optional<CommandResult> runReadBuiltin(const CommandRuntime& runtime,
                                            const std::vector<std::string>& argv,
                                            CommandEnvironment& environment,
                                            std::string_view standardInput,
                                            const std::string& name) {
    if (name == "ls") {
        bool all = false;
        bool longListing = false;
        std::vector<std::string> paths;
        for (size_t index = 1; index < argv.size(); ++index) {
            if (argv[index] == "-a") all = true;
            else if (argv[index] == "-l") longListing = true;
            else if (argv[index] == "-la" || argv[index] == "-al") {
                all = true;
                longListing = true;
            } else if (!argv[index].empty() && argv[index][0] == '-') {
                return failure(kUsageError, "ls: unsupported option");
            } else paths.push_back(argv[index]);
        }
        if (paths.empty()) paths.push_back(".");
        CommandResult result;
        for (size_t pathIndex = 0; pathIndex < paths.size(); ++pathIndex) {
            std::string error;
            const auto path = resolvePath(environment, paths[pathIndex], false, error);
            if (!path.has_value()) {
                result.exitCode = 1;
                result.stderrText += "ls: " + error + "\n";
                continue;
            }
            std::error_code ec;
            if (std::filesystem::is_directory(*path, ec)) {
                std::vector<std::filesystem::directory_entry> entries;
                for (std::filesystem::directory_iterator iterator(*path, ec);
                     !ec && iterator != std::filesystem::directory_iterator();
                     iterator.increment(ec)) {
                    if (!all && iterator->path().filename().string().starts_with('.')) continue;
                    entries.push_back(*iterator);
                }
                if (ec) {
                    result.exitCode = 1;
                    result.stderrText += "ls: cannot enumerate " + paths[pathIndex] + "\n";
                    continue;
                }
                std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
                    return left.path().filename() < right.path().filename();
                });
                for (const auto& entry : entries) {
                    if (longListing) {
                        const bool directory = entry.is_directory(ec);
                        const uintmax_t size = directory ? 0 : entry.file_size(ec);
                        result.stdoutText += std::string(directory ? "d " : "- ") +
                            std::to_string(ec ? 0 : size) + " ";
                        ec.clear();
                    }
                    result.stdoutText += entry.path().filename().string() + "\n";
                }
            } else if (std::filesystem::exists(*path, ec)) {
                result.stdoutText += path->filename().string() + "\n";
            } else {
                result.exitCode = 1;
                result.stderrText += "ls: " + paths[pathIndex] + ": not found\n";
            }
        }
        return result;
    }

    if (name == "cat") {
        CommandResult result;
        if (argv.size() == 1) {
            appendBounded(result.stdoutText, standardInput, runtime.limits().maxOutputBytes,
                          result.outputTruncated);
            if (result.outputTruncated) result.exitCode = kLimitError;
            return result;
        }
        for (size_t index = 1; index < argv.size(); ++index) {
            if (argv[index] == "-") {
                appendBounded(result.stdoutText, standardInput, runtime.limits().maxOutputBytes,
                              result.outputTruncated);
                continue;
            }
            std::string error;
            const auto path = resolvePath(environment, argv[index], false, error);
            if (!path.has_value()) {
                result.exitCode = 1;
                result.stderrText += "cat: " + error + "\n";
                continue;
            }
            const auto contents = readFileBounded(*path, runtime.limits().maxInputBytes, error);
            if (!contents.has_value()) {
                result.exitCode = 1;
                result.stderrText += "cat: " + error + "\n";
                continue;
            }
            appendBounded(result.stdoutText, *contents, runtime.limits().maxOutputBytes,
                          result.outputTruncated);
        }
        if (result.outputTruncated && result.exitCode == 0) result.exitCode = kLimitError;
        return result;
    }

    if (name == "readlink" || name == "realpath" || name == "stat") {
        if (argv.size() != 2) return failure(kUsageError, name + ": expected one path");
        std::string error;
        const auto path = name == "realpath"
            ? resolvePath(environment, argv[1], false, error)
            : resolveMutationLeaf(environment, argv[1], error);
        if (!path.has_value()) return failure(1, name + ": " + error);
        std::error_code ec;
        CommandResult result;
        if (name == "readlink") {
            const auto target = std::filesystem::read_symlink(*path, ec);
            if (ec) return failure(1, "readlink: not a symbolic link");
            result.stdoutText = target.generic_string() + "\n";
        } else if (name == "realpath") {
            result.stdoutText = guestPathFor(environment, *path) + "\n";
        } else {
            const auto status = std::filesystem::symlink_status(*path, ec);
            if (ec) return failure(1, "stat: cannot stat path");
            result.stdoutText = "File: " + guestPathFor(environment, *path) + "\n";
            result.stdoutText += "Type: " + std::string(
                std::filesystem::is_directory(status) ? "directory" :
                std::filesystem::is_symlink(status) ? "symlink" : "file") + "\n";
            if (std::filesystem::is_regular_file(status)) {
                result.stdoutText += "Size: " + std::to_string(std::filesystem::file_size(*path, ec)) + "\n";
            }
        }
        return result;
    }

    return std::nullopt;
}

}  // namespace mosaic::process::detail
