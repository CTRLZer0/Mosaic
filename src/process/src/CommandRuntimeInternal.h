/*
 * Mosaic — virtual command runtime internals.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Private declarations shared by the shell engine and builtin command set.
 */
#pragma once

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mosaic/process/CommandRuntime.h>

namespace mosaic::process::detail {

inline constexpr int kUsageError = 2;
inline constexpr int kNotFound = 127;
inline constexpr int kIoError = 74;
inline constexpr int kLimitError = 75;
inline constexpr char kLiteralDollar = '\x1d';

enum class TokenKind { Word, Pipe, And, Or, Semicolon, Input, Output, Append };

struct Token {
    TokenKind kind = TokenKind::Word;
    std::string text;
};

struct SimpleCommand {
    std::vector<std::string> arguments;
    std::optional<std::string> inputPath;
    std::optional<std::string> outputPath;
    bool appendOutput = false;
};

enum class Connector { Always, And, Or };

struct Pipeline {
    std::vector<SimpleCommand> commands;
    Connector next = Connector::Always;
};

bool validVariableName(std::string_view name);
bool isSupportedName(std::string_view raw);
std::vector<std::string> allSupportedCommands();
std::optional<std::string> expandWord(std::string_view input,
                                      const CommandEnvironment& environment,
                                      std::string& error);
void appendBounded(std::string& destination, std::string_view value,
                   size_t limit, bool& truncated);
std::string commandName(std::string_view raw);
CommandResult failure(int code, std::string message);
std::optional<long long> parseInteger(std::string_view text);
std::vector<std::string> splitLines(std::string_view input);
std::string joinLines(const std::vector<std::string>& lines, bool finalNewline);

struct ResolvedEnvironment {
    std::filesystem::path root;
    std::filesystem::path cwd;
};

std::optional<ResolvedEnvironment> normalizedEnvironment(CommandEnvironment& environment,
                                                         std::string& error);
std::optional<std::filesystem::path> resolvePath(CommandEnvironment& environment,
                                                 std::string_view guestPath,
                                                 bool mayNotExist,
                                                 std::string& error);
std::string guestPathFor(CommandEnvironment& environment,
                         const std::filesystem::path& hostPath);
std::optional<std::string> readFileBounded(const std::filesystem::path& path,
                                           size_t limit,
                                           std::string& error);
bool writeFile(const std::filesystem::path& path,
               std::string_view contents,
               bool append,
               std::string& error);

/// Resolves a command through the guest PATH without ever escaping the configured
/// command root. Absolute/relative command paths are accepted only when they
/// resolve inside that root. The returned path is a host path used internally.
std::optional<std::filesystem::path> resolveExecutable(CommandEnvironment& environment,
                                                       std::string_view command,
                                                       std::string& error);

/// Runs an executable script discovered through PATH. Shebangs for sh/bash/zsh,
/// env, node, python and bun are translated back through CommandRuntime so the
/// same sandbox/tool broker remains authoritative. Non-script Mach-O files are
/// deliberately left to the isolated executable/runtime launcher.
std::optional<CommandResult> runPathExecutable(const CommandRuntime& runtime,
                                               const std::vector<std::string>& argv,
                                               CommandEnvironment& environment,
                                               std::string_view standardInput);

std::optional<std::vector<Token>> tokenize(std::string_view input,
                                           const CommandLimits& limits,
                                           std::string& error);
std::optional<std::vector<Pipeline>> parsePipelines(const std::vector<Token>& tokens,
                                                    const CommandLimits& limits,
                                                    std::string& error);

std::optional<CommandResult> runShellBuiltin(const CommandRuntime& runtime,
                                             const std::vector<std::string>& argv,
                                             CommandEnvironment& environment,
                                             std::string_view standardInput,
                                             const std::string& name);
std::optional<CommandResult> runSystemBuiltin(const CommandRuntime& runtime,
                                              const std::vector<std::string>& argv,
                                              CommandEnvironment& environment,
                                              std::string_view standardInput,
                                              const std::string& name);
std::optional<CommandResult> runReadBuiltin(const CommandRuntime& runtime,
                                            const std::vector<std::string>& argv,
                                            CommandEnvironment& environment,
                                            std::string_view standardInput,
                                            const std::string& name);
std::optional<CommandResult> runTextBuiltin(const CommandRuntime& runtime,
                                            const std::vector<std::string>& argv,
                                            CommandEnvironment& environment,
                                            std::string_view standardInput,
                                            const std::string& name);
std::optional<CommandResult> runWriteBuiltin(const CommandRuntime& runtime,
                                             const std::vector<std::string>& argv,
                                             CommandEnvironment& environment,
                                             std::string_view standardInput,
                                             const std::string& name);
std::optional<CommandResult> runArchiveBuiltin(const CommandRuntime& runtime,
                                               const std::vector<std::string>& argv,
                                               CommandEnvironment& environment,
                                               std::string_view standardInput,
                                               const std::string& name);

CommandResult runBuiltin(const CommandRuntime& runtime,
                         const std::vector<std::string>& argv,
                         CommandEnvironment& environment,
                         std::string_view standardInput);

}  // namespace mosaic::process::detail
