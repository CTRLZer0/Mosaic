/*
 * Mosaic — virtual command runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

namespace mosaic::process::detail {

std::optional<std::vector<Pipeline>> parsePipelines(const std::vector<Token>& tokens,
                                                    const CommandLimits& limits,
                                                    std::string& error) {
    std::vector<Pipeline> pipelines;
    Pipeline pipeline;
    SimpleCommand command;
    size_t commandCount = 0;

    auto finishCommand = [&]() -> bool {
        if (command.arguments.empty()) {
            error = "missing command";
            return false;
        }
        if (command.arguments.size() > limits.maxArguments) {
            error = "command has too many arguments";
            return false;
        }
        pipeline.commands.push_back(std::move(command));
        command = {};
        if (++commandCount > limits.maxCommands) {
            error = "command chain exceeds configured limit";
            return false;
        }
        return true;
    };
    auto finishPipeline = [&](Connector connector) -> bool {
        if (!finishCommand()) return false;
        pipeline.next = connector;
        pipelines.push_back(std::move(pipeline));
        pipeline = {};
        return true;
    };

    for (size_t index = 0; index < tokens.size(); ++index) {
        const Token& token = tokens[index];
        if (token.kind == TokenKind::Word) {
            command.arguments.push_back(token.text);
            continue;
        }
        if (token.kind == TokenKind::Input || token.kind == TokenKind::Output ||
            token.kind == TokenKind::Append) {
            if (index + 1 >= tokens.size() || tokens[index + 1].kind != TokenKind::Word) {
                error = "redirection requires a path";
                return std::nullopt;
            }
            const std::string path = tokens[++index].text;
            if (token.kind == TokenKind::Input) command.inputPath = path;
            else {
                command.outputPath = path;
                command.appendOutput = token.kind == TokenKind::Append;
            }
            continue;
        }
        if (token.kind == TokenKind::Pipe) {
            if (!finishCommand()) return std::nullopt;
            continue;
        }
        const Connector connector = token.kind == TokenKind::And ? Connector::And
            : token.kind == TokenKind::Or ? Connector::Or : Connector::Always;
        if (!finishPipeline(connector)) return std::nullopt;
    }
    if (!command.arguments.empty() || !pipeline.commands.empty()) {
        if (!finishPipeline(Connector::Always)) return std::nullopt;
    } else if (!tokens.empty() && tokens.back().kind != TokenKind::Semicolon) {
        error = "command line ends with an operator";
        return std::nullopt;
    }
    return pipelines;
}


}  // namespace mosaic::process::detail
