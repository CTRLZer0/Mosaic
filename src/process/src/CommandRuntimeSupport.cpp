/*
 * Mosaic — virtual command runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <filesystem>
#include <optional>

namespace mosaic::process::detail {

const std::array<std::string_view, 44> kCommands{
    "[",        "basename", "bash",    "cat",      "cd",      "chmod",
    "command",  "cp",       "date",    "dirname",  "echo",    "env",
    "export",   "false",    "grep",    "head",     "id",      "install",
    "ln",       "ls",       "mkdir",   "mktemp",   "mosaic-procbench", "mv",
    "printenv", "printf",   "pwd",      "readlink", "realpath", "rm",
    "rmdir",    "sh",       "sort",     "stat",     "tail",     "tar",
    "test",     "touch",    "true",     "type",     "uname",    "uniq",
    "unset",    "wc",
};

bool isVariableStart(char value) {
    return std::isalpha(static_cast<unsigned char>(value)) != 0 || value == '_';
}

bool isVariableChar(char value) {
    return std::isalnum(static_cast<unsigned char>(value)) != 0 || value == '_';
}

bool validVariableName(std::string_view name) {
    if (name.empty() || !isVariableStart(name.front())) return false;
    return std::all_of(name.begin() + 1, name.end(), isVariableChar);
}

std::optional<std::string> expandWord(std::string_view input,
                                      const CommandEnvironment& environment,
                                      std::string& error) {
    std::string output;
    for (size_t index = 0; index < input.size(); ++index) {
        if (input[index] == kLiteralDollar) {
            output.push_back('$');
            continue;
        }
        if (input[index] != '$') {
            output.push_back(input[index]);
            continue;
        }
        if (index + 1 >= input.size()) {
            output.push_back('$');
            continue;
        }
        size_t start = index + 1;
        size_t end = start;
        if (input[start] == '(' || input[start] == '`') {
            error = "command substitution is not supported";
            return std::nullopt;
        }
        if (input[start] == '{') {
            start += 1;
            end = start;
            while (end < input.size() && input[end] != '}') ++end;
            if (end == input.size()) {
                error = "unterminated variable expansion";
                return std::nullopt;
            }
            const std::string name(input.substr(start, end - start));
            if (!validVariableName(name)) {
                error = "invalid variable name";
                return std::nullopt;
            }
            const auto found = environment.variables.find(name);
            if (found != environment.variables.end()) output += found->second;
            index = end;
            continue;
        }
        if (!isVariableStart(input[start])) {
            output.push_back('$');
            continue;
        }
        while (end < input.size() && isVariableChar(input[end])) ++end;
        const std::string name(input.substr(start, end - start));
        const auto found = environment.variables.find(name);
        if (found != environment.variables.end()) output += found->second;
        index = end - 1;
    }
    return output;
}

std::string commandName(std::string_view raw) {
    if (raw.empty()) return {};
    const std::filesystem::path path{std::string(raw)};
    return path.filename().string();
}

bool isSupportedName(std::string_view raw) {
    const auto name = commandName(raw);
    if (name == "zsh" || name == "which" || name == "whoami") return true;
    return std::find(kCommands.begin(), kCommands.end(), name) != kCommands.end();
}

std::vector<std::string> allSupportedCommands() {
    std::vector<std::string> commands;
    commands.reserve(kCommands.size() + 3);
    for (const auto command : kCommands) commands.emplace_back(command);
    commands.emplace_back("which");
    commands.emplace_back("whoami");
    commands.emplace_back("zsh");
    std::sort(commands.begin(), commands.end());
    return commands;
}

void appendBounded(std::string& destination, std::string_view value, size_t limit,
                   bool& truncated) {
    if (destination.size() >= limit) {
        truncated = truncated || !value.empty();
        return;
    }
    const size_t available = limit - destination.size();
    const size_t count = std::min(available, value.size());
    destination.append(value.data(), count);
    truncated = truncated || count != value.size();
}

CommandResult failure(int code, std::string message) {
    CommandResult result;
    result.exitCode = code;
    result.stderrText = std::move(message);
    if (!result.stderrText.empty() && result.stderrText.back() != '\n') result.stderrText.push_back('\n');
    return result;
}

std::optional<long long> parseInteger(std::string_view text) {
    long long value = 0;
    const auto* begin = text.data();
    const auto* end = text.data() + text.size();
    const auto parsed = std::from_chars(begin, end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end) return std::nullopt;
    return value;
}

std::vector<std::string> splitLines(std::string_view input) {
    std::vector<std::string> lines;
    size_t offset = 0;
    while (offset < input.size()) {
        const size_t next = input.find('\n', offset);
        if (next == std::string_view::npos) {
            lines.emplace_back(input.substr(offset));
            break;
        }
        lines.emplace_back(input.substr(offset, next - offset));
        offset = next + 1;
    }
    if (input.empty()) return lines;
    if (input.back() == '\n') lines.emplace_back();
    return lines;
}

std::string joinLines(const std::vector<std::string>& lines, bool finalNewline) {
    std::string output;
    for (size_t index = 0; index < lines.size(); ++index) {
        output += lines[index];
        if (index + 1 < lines.size() || finalNewline) output.push_back('\n');
    }
    return output;
}

}  // namespace mosaic::process::detail
