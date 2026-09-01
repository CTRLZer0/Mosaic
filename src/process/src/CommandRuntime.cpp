/*
 * Mosaic — virtual command runtime entry points.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Public execution API and bounded pipeline orchestration.
 * Changelog:
 * - 2026-08-29: carry isolated native executable launcher through command dispatch.
 * - 2026-08-29: expose environment-aware PATH command lookup.
 * - 2026-08-29: expose registered userland tools through the command runtime.
 * - 2026-08-27: initial in-process command runtime.
 */
#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/ExecutableLauncher.h>
#include <mosaic/process/ToolRegistry.h>
#include "CommandRuntimeInternal.h"

#include <algorithm>
#include <utility>

namespace mosaic::process {

CommandRuntime::CommandRuntime(CommandLimits limits,
                               std::shared_ptr<ToolRegistry> toolRegistry,
                               std::shared_ptr<ExecutableLauncher> executableLauncher)
    : limits_(limits),
      toolRegistry_(std::move(toolRegistry)),
      executableLauncher_(std::move(executableLauncher)) {
    limits_.maxCommandBytes = std::max<size_t>(1, limits_.maxCommandBytes);
    limits_.maxInputBytes = std::max<size_t>(1, limits_.maxInputBytes);
    limits_.maxOutputBytes = std::max<size_t>(1, limits_.maxOutputBytes);
    limits_.maxArguments = std::max<size_t>(1, limits_.maxArguments);
    limits_.maxCommands = std::max<size_t>(1, limits_.maxCommands);
}

bool CommandRuntime::supports(std::string_view command) const {
    if (detail::isSupportedName(command)) return true;
    return toolRegistry_ != nullptr && toolRegistry_->supports(command);
}

bool CommandRuntime::supports(std::string_view command,
                              CommandEnvironment& environment) const {
    if (supports(command)) return true;
    std::string error;
    return detail::resolveExecutable(environment, command, error).has_value();
}

std::vector<std::string> CommandRuntime::supportedCommands() const {
    std::vector<std::string> commands = detail::allSupportedCommands();
    if (toolRegistry_ != nullptr) {
        const auto tools = toolRegistry_->tools();
        commands.reserve(commands.size() + tools.size());
        for (const auto& tool : tools) commands.push_back(tool.name);
        std::sort(commands.begin(), commands.end());
        commands.erase(std::unique(commands.begin(), commands.end()), commands.end());
    }
    return commands;
}

CommandResult CommandRuntime::runArgv(const std::vector<std::string>& arguments,
                                      CommandEnvironment& environment,
                                      std::string_view standardInput) const {
    if (arguments.size() > limits_.maxArguments) return detail::failure(detail::kLimitError, "too many command arguments");
    if (standardInput.size() > limits_.maxInputBytes) return detail::failure(detail::kLimitError, "standard input exceeds configured limit");
    std::string error;
    if (!detail::normalizedEnvironment(environment, error).has_value()) return detail::failure(detail::kIoError, error);
    CommandResult result = detail::runBuiltin(*this, arguments, environment, standardInput);
    if (result.stdoutText.size() > limits_.maxOutputBytes) {
        result.stdoutText.resize(limits_.maxOutputBytes);
        result.outputTruncated = true;
        if (result.exitCode == 0) result.exitCode = detail::kLimitError;
    }
    if (result.stderrText.size() > limits_.maxOutputBytes) {
        result.stderrText.resize(limits_.maxOutputBytes);
        result.outputTruncated = true;
        if (result.exitCode == 0) result.exitCode = detail::kLimitError;
    }
    return result;
}

CommandResult CommandRuntime::run(std::string_view commandLine,
                                  CommandEnvironment& environment) const {
    std::string error;
    if (!detail::normalizedEnvironment(environment, error).has_value()) return detail::failure(detail::kIoError, error);
    const auto tokens = detail::tokenize(commandLine, limits_, error);
    if (!tokens.has_value()) return detail::failure(detail::kUsageError, error);
    if (tokens->empty()) return {};
    const auto pipelines = detail::parsePipelines(*tokens, limits_, error);
    if (!pipelines.has_value()) return detail::failure(detail::kUsageError, error);

    CommandResult aggregate;
    int previousExitCode = 0;
    detail::Connector previousConnector = detail::Connector::Always;
    for (const auto& pipeline : *pipelines) {
        const bool execute = previousConnector == detail::Connector::Always ||
            (previousConnector == detail::Connector::And && previousExitCode == 0) ||
            (previousConnector == detail::Connector::Or && previousExitCode != 0);
        if (!execute) {
            previousConnector = pipeline.next;
            continue;
        }

        std::string pipelineInput;
        std::string pipelineStderr;
        bool pipelineTruncated = false;
        CommandResult current;
        for (const auto& command : pipeline.commands) {
            std::vector<std::string> expandedArguments;
            expandedArguments.reserve(command.arguments.size());
            bool expansionFailed = false;
            for (const auto& argument : command.arguments) {
                const auto expanded = detail::expandWord(argument, environment, error);
                if (!expanded.has_value()) { expansionFailed = true; break; }
                expandedArguments.push_back(*expanded);
            }
            if (expansionFailed) { current = detail::failure(detail::kUsageError, error); break; }
            if (command.inputPath.has_value()) {
                const auto expandedInput = detail::expandWord(*command.inputPath, environment, error);
                if (!expandedInput.has_value()) { current = detail::failure(detail::kUsageError, error); break; }
                const auto path = detail::resolvePath(environment, *expandedInput, false, error);
                if (!path.has_value()) { current = detail::failure(1, "redirection: " + error); break; }
                const auto contents = detail::readFileBounded(*path, limits_.maxInputBytes, error);
                if (!contents.has_value()) { current = detail::failure(1, "redirection: " + error); break; }
                pipelineInput = *contents;
            }
            current = runArgv(expandedArguments, environment, pipelineInput);
            pipelineTruncated = pipelineTruncated || current.outputTruncated;
            detail::appendBounded(pipelineStderr, current.stderrText, limits_.maxOutputBytes, pipelineTruncated);
            current.stderrText.clear();
            if (command.outputPath.has_value()) {
                const auto expandedOutput = detail::expandWord(*command.outputPath, environment, error);
                if (!expandedOutput.has_value()) { current = detail::failure(detail::kUsageError, error); break; }
                const auto path = detail::resolvePath(environment, *expandedOutput, true, error);
                if (!path.has_value() || !detail::writeFile(path.value_or(std::filesystem::path{}), current.stdoutText,
                                                    command.appendOutput, error)) {
                    current = detail::failure(1, "redirection: " + error);
                    break;
                }
                current.stdoutText.clear();
            }
            pipelineInput = current.stdoutText;
            if (pipelineInput.size() > limits_.maxInputBytes && &command != &pipeline.commands.back()) {
                current = detail::failure(detail::kLimitError, "pipeline input exceeds configured limit");
                break;
            }
        }
        aggregate.outputTruncated = aggregate.outputTruncated || pipelineTruncated;
        detail::appendBounded(aggregate.stdoutText, current.stdoutText, limits_.maxOutputBytes, aggregate.outputTruncated);
        detail::appendBounded(aggregate.stderrText, pipelineStderr, limits_.maxOutputBytes, aggregate.outputTruncated);
        detail::appendBounded(aggregate.stderrText, current.stderrText, limits_.maxOutputBytes, aggregate.outputTruncated);
        previousExitCode = current.exitCode;
        aggregate.exitCode = current.exitCode;
        previousConnector = pipeline.next;
    }
    if (aggregate.outputTruncated && aggregate.exitCode == 0) aggregate.exitCode = detail::kLimitError;
    return aggregate;
}

}  // namespace mosaic::process
