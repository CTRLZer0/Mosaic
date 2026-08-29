/*
 * Mosaic — virtual command builtins.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: bounded text-processing commands used by the virtual CLI runtime.
 * Changelog:
 * - 2026-08-29: support grep -E/-F and combined installer flags.
 * - 2026-08-27: initial grep/head/tail/sort/uniq/wc compatibility set.
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

#include <algorithm>
#include <cctype>
#include <regex>
#include <sstream>

namespace mosaic::process::detail {
namespace {

std::optional<std::string> loadTextInput(const CommandRuntime& runtime,
                                         CommandEnvironment& environment,
                                         const std::vector<std::string>& argv,
                                         size_t fileIndex,
                                         std::string_view standardInput,
                                         std::string& error) {
    if (fileIndex >= argv.size() || argv[fileIndex] == "-") {
        if (standardInput.size() > runtime.limits().maxInputBytes) {
            error = "standard input exceeds command runtime limit";
            return std::nullopt;
        }
        return std::string(standardInput);
    }
    if (fileIndex + 1 != argv.size()) {
        error = "multiple input files are not supported by this compatibility command";
        return std::nullopt;
    }
    const auto path = resolvePath(environment, argv[fileIndex], false, error);
    if (!path.has_value()) return std::nullopt;
    return readFileBounded(*path, runtime.limits().maxInputBytes, error);
}

std::vector<std::string> logicalLines(std::string_view input) {
    auto lines = splitLines(input);
    if (!lines.empty() && input.ends_with('\n') && lines.back().empty()) lines.pop_back();
    return lines;
}

std::optional<size_t> parseNonNegativeCount(std::string_view value) {
    const auto parsed = parseInteger(value);
    if (!parsed.has_value() || *parsed < 0) return std::nullopt;
    return static_cast<size_t>(*parsed);
}

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](char character) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    });
    return value;
}

}  // namespace

std::optional<CommandResult> runTextBuiltin(const CommandRuntime& runtime,
                                            const std::vector<std::string>& argv,
                                            CommandEnvironment& environment,
                                            std::string_view standardInput,
                                            const std::string& name) {
    if (name == "grep") {
        bool ignoreCase = false;
        bool lineNumbers = false;
        bool invert = false;
        bool quiet = false;
        bool extendedRegex = false;
        bool fixedStrings = false;
        size_t index = 1;
        for (; index < argv.size() && argv[index].size() > 1 && argv[index][0] == '-'; ++index) {
            if (argv[index] == "--") { ++index; break; }
            const std::string& option = argv[index];
            for (size_t flag = 1; flag < option.size(); ++flag) {
                if (option[flag] == 'i') ignoreCase = true;
                else if (option[flag] == 'n') lineNumbers = true;
                else if (option[flag] == 'v') invert = true;
                else if (option[flag] == 'q') quiet = true;
                else if (option[flag] == 'E') extendedRegex = true;
                else if (option[flag] == 'F') fixedStrings = true;
                else return failure(kUsageError, "grep: unsupported option");
            }
        }
        if (extendedRegex && fixedStrings) return failure(kUsageError, "grep: -E and -F are mutually exclusive");
        if (index >= argv.size()) return failure(kUsageError, "grep: missing pattern");
        std::string pattern = argv[index++];
        std::string error;
        const auto input = loadTextInput(runtime, environment, argv, index, standardInput, error);
        if (!input.has_value()) return failure(1, "grep: " + error);

        std::optional<std::regex> expression;
        if (extendedRegex) {
            try {
                auto flags = std::regex_constants::extended;
                if (ignoreCase) flags |= std::regex_constants::icase;
                expression.emplace(pattern, flags);
            } catch (const std::regex_error& regexError) {
                return failure(2, std::string("grep: invalid regular expression: ") + regexError.what());
            }
        } else if (ignoreCase) {
            pattern = lowercase(std::move(pattern));
        }

        CommandResult result;
        bool matchedAny = false;
        const auto lines = logicalLines(*input);
        for (size_t lineIndex = 0; lineIndex < lines.size(); ++lineIndex) {
            bool matches = false;
            if (expression.has_value()) {
                matches = std::regex_search(lines[lineIndex], *expression);
            } else {
                const std::string compared = ignoreCase ? lowercase(lines[lineIndex]) : lines[lineIndex];
                matches = compared.find(pattern) != std::string::npos;
            }
            if (invert) matches = !matches;
            if (!matches) continue;
            matchedAny = true;
            if (quiet) break;
            if (lineNumbers) result.stdoutText += std::to_string(lineIndex + 1) + ":";
            result.stdoutText += lines[lineIndex] + "\n";
        }
        result.exitCode = matchedAny ? 0 : 1;
        return result;
    }

    if (name == "head" || name == "tail") {
        size_t count = 10;
        size_t index = 1;
        if (index < argv.size() && argv[index] == "-n") {
            if (++index >= argv.size()) return failure(kUsageError, name + ": missing line count");
            const auto parsed = parseNonNegativeCount(argv[index++]);
            if (!parsed.has_value()) return failure(kUsageError, name + ": invalid line count");
            count = *parsed;
        } else if (index < argv.size() && argv[index].size() > 1 && argv[index][0] == '-') {
            const auto parsed = parseNonNegativeCount(std::string_view(argv[index]).substr(1));
            if (parsed.has_value()) {
                count = *parsed;
                ++index;
            }
        }
        std::string error;
        const auto input = loadTextInput(runtime, environment, argv, index, standardInput, error);
        if (!input.has_value()) return failure(1, name + ": " + error);
        const auto lines = logicalLines(*input);
        CommandResult result;
        if (name == "head") {
            const size_t end = std::min(count, lines.size());
            for (size_t line = 0; line < end; ++line) result.stdoutText += lines[line] + "\n";
        } else {
            const size_t begin = lines.size() > count ? lines.size() - count : 0;
            for (size_t line = begin; line < lines.size(); ++line) result.stdoutText += lines[line] + "\n";
        }
        return result;
    }

    if (name == "sort") {
        bool reverse = false;
        size_t index = 1;
        if (index < argv.size() && argv[index] == "-r") {
            reverse = true;
            ++index;
        }
        std::string error;
        const auto input = loadTextInput(runtime, environment, argv, index, standardInput, error);
        if (!input.has_value()) return failure(1, "sort: " + error);
        auto lines = logicalLines(*input);
        std::sort(lines.begin(), lines.end());
        if (reverse) std::reverse(lines.begin(), lines.end());
        CommandResult result;
        for (const auto& line : lines) result.stdoutText += line + "\n";
        return result;
    }

    if (name == "uniq") {
        bool withCounts = false;
        size_t index = 1;
        if (index < argv.size() && argv[index] == "-c") {
            withCounts = true;
            ++index;
        }
        std::string error;
        const auto input = loadTextInput(runtime, environment, argv, index, standardInput, error);
        if (!input.has_value()) return failure(1, "uniq: " + error);
        const auto lines = logicalLines(*input);
        CommandResult result;
        for (size_t line = 0; line < lines.size();) {
            size_t next = line + 1;
            while (next < lines.size() && lines[next] == lines[line]) ++next;
            if (withCounts) result.stdoutText += std::to_string(next - line) + " ";
            result.stdoutText += lines[line] + "\n";
            line = next;
        }
        return result;
    }

    if (name == "wc") {
        bool countLines = false;
        bool countWords = false;
        bool countBytes = false;
        size_t index = 1;
        for (; index < argv.size() && argv[index].size() > 1 && argv[index][0] == '-'; ++index) {
            for (size_t flag = 1; flag < argv[index].size(); ++flag) {
                if (argv[index][flag] == 'l') countLines = true;
                else if (argv[index][flag] == 'w') countWords = true;
                else if (argv[index][flag] == 'c') countBytes = true;
                else return failure(kUsageError, "wc: unsupported option");
            }
        }
        if (!countLines && !countWords && !countBytes) {
            countLines = countWords = countBytes = true;
        }
        std::string error;
        const auto input = loadTextInput(runtime, environment, argv, index, standardInput, error);
        if (!input.has_value()) return failure(1, "wc: " + error);

        const size_t lines = static_cast<size_t>(std::count(input->begin(), input->end(), '\n'));
        size_t words = 0;
        bool insideWord = false;
        for (const char character : *input) {
            if (std::isspace(static_cast<unsigned char>(character))) insideWord = false;
            else if (!insideWord) {
                ++words;
                insideWord = true;
            }
        }
        CommandResult result;
        if (countLines) result.stdoutText += std::to_string(lines) + " ";
        if (countWords) result.stdoutText += std::to_string(words) + " ";
        if (countBytes) result.stdoutText += std::to_string(input->size()) + " ";
        if (!result.stdoutText.empty()) result.stdoutText.back() = '\n';
        return result;
    }

    return std::nullopt;
}

}  // namespace mosaic::process::detail
