/*
 * Mosaic — guest PATH executable resolution.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Resolves installed userland commands inside the sandbox root and
 *         dispatches scripts/runtimes/native images without host fork/exec.
 * Changelog:
 * - 2026-08-29: route non-shebang executable images to isolated launcher hook.
 * - 2026-08-29: handle env -S and avoid feeding shebang comments to shell parser.
 * - 2026-08-29: initial PATH/shebang execution support.
 */
#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/ExecutableLauncher.h>
#include "CommandRuntimeInternal.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace mosaic::process::detail {
namespace {

std::vector<std::string> splitColon(std::string_view value) {
    std::vector<std::string> result;
    size_t offset = 0;
    while (offset <= value.size()) {
        const size_t next = value.find(':', offset);
        result.emplace_back(value.substr(offset, next == std::string_view::npos
            ? value.size() - offset : next - offset));
        if (next == std::string_view::npos) break;
        offset = next + 1;
    }
    return result;
}

bool regularExecutable(const std::filesystem::path& path) {
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status)) return false;
    const auto permissions = status.permissions();
    using perms = std::filesystem::perms;
    return (permissions & (perms::owner_exec | perms::group_exec | perms::others_exec)) != perms::none;
}

std::vector<std::string> shebangWords(std::string_view line) {
    if (!line.starts_with("#!")) return {};
    line.remove_prefix(2);
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
    std::vector<std::string> words;
    std::istringstream input{std::string(line)};
    std::string word;
    while (input >> word) words.push_back(std::move(word));
    return words;
}

}  // namespace

std::optional<std::filesystem::path> resolveExecutable(CommandEnvironment& environment,
                                                       std::string_view command,
                                                       std::string& error) {
    if (command.empty()) return std::nullopt;
    if (command.find('/') != std::string_view::npos) {
        const auto resolved = resolvePath(environment, command, false, error);
        if (resolved.has_value() && regularExecutable(*resolved)) return resolved;
        return std::nullopt;
    }

    const auto foundPath = environment.variables.find("PATH");
    const std::string pathValue = foundPath == environment.variables.end()
        ? "/usr/local/bin:/usr/bin:/bin"
        : foundPath->second;
    for (const auto& directory : splitColon(pathValue)) {
        const std::string guestDirectory = directory.empty() ? "." : directory;
        const std::string candidate = guestDirectory == "/"
            ? "/" + std::string(command)
            : guestDirectory + "/" + std::string(command);
        std::string candidateError;
        const auto resolved = resolvePath(environment, candidate, false, candidateError);
        if (resolved.has_value() && regularExecutable(*resolved)) return resolved;
    }
    return std::nullopt;
}

std::optional<CommandResult> runPathExecutable(const CommandRuntime& runtime,
                                               const std::vector<std::string>& argv,
                                               CommandEnvironment& environment,
                                               std::string_view standardInput) {
    if (argv.empty()) return std::nullopt;
    std::string error;
    const auto executable = resolveExecutable(environment, argv.front(), error);
    if (!executable.has_value()) return std::nullopt;

    std::ifstream stream(*executable, std::ios::binary);
    if (!stream) return failure(kIoError, commandName(argv.front()) + ": cannot open executable");
    std::string firstLine;
    std::getline(stream, firstLine);
    if (firstLine.size() > 4096) return failure(kUsageError, commandName(argv.front()) + ": shebang too long");
    const auto shebang = shebangWords(firstLine);
    if (shebang.empty()) {
        const auto launcher = runtime.executableLauncher();
        if (launcher == nullptr || !launcher->supportsExecutable(*executable)) {
            return failure(126, commandName(argv.front()) +
                ": executable format is not available in this Mosaic session");
        }
        return launcher->runExecutable(runtime, *executable, argv, environment, standardInput);
    }

    std::vector<std::string> interpreter;
    size_t shebangArg = 1;
    std::string interpreterName = commandName(shebang.front());
    if (interpreterName == "env") {
        if (shebang.size() < 2) return failure(126, commandName(argv.front()) + ": invalid env shebang");
        shebangArg = 1;
        if (shebang[shebangArg] == "-S") ++shebangArg;
        if (shebangArg >= shebang.size()) return failure(126, commandName(argv.front()) + ": invalid env shebang");
        interpreterName = commandName(shebang[shebangArg++]);
    }
    interpreter.push_back(interpreterName);
    for (size_t index = shebangArg; index < shebang.size(); ++index) interpreter.push_back(shebang[index]);

    if (interpreterName == "sh" || interpreterName == "bash" || interpreterName == "zsh") {
        const std::string script((std::istreambuf_iterator<char>(stream)),
                                 std::istreambuf_iterator<char>());
        return runtime.run(script, environment);
    }

    const std::string guestScript = guestPathFor(environment, *executable);
    interpreter.push_back(guestScript);
    interpreter.insert(interpreter.end(), argv.begin() + 1, argv.end());
    return runtime.runArgv(interpreter, environment, standardInput);
}

}  // namespace mosaic::process::detail
