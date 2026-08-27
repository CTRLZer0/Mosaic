/*
 * Mosaic — virtual command runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

#include <cctype>

namespace mosaic::process::detail {

std::optional<std::vector<Token>> tokenize(std::string_view input,
                                           const CommandLimits& limits,
                                           std::string& error) {
    if (input.size() > limits.maxCommandBytes) {
        error = "command line exceeds configured limit";
        return std::nullopt;
    }
    std::vector<Token> tokens;
    std::string word;
    bool wordStarted = false;
    enum class Quote { None, Single, Double } quote = Quote::None;

    auto flush = [&] {
        if (!wordStarted) return;
        tokens.push_back({TokenKind::Word, std::move(word)});
        word.clear();
        wordStarted = false;
    };
    for (size_t index = 0; index < input.size(); ++index) {
        const char value = input[index];
        if (quote == Quote::Single) {
            if (value == '\'') quote = Quote::None;
            else word.push_back(value == '$' ? kLiteralDollar : value);
            wordStarted = true;
            continue;
        }
        if (quote == Quote::Double) {
            if (value == '"') {
                quote = Quote::None;
                wordStarted = true;
            } else if (value == '\\' && index + 1 < input.size()) {
                const char next = input[++index];
                if (next == '$') word.push_back(kLiteralDollar);
                else if (next == '"' || next == '\\') word.push_back(next);
                else {
                    word.push_back('\\');
                    word.push_back(next);
                }
                wordStarted = true;
            } else if (value == '$') {
                if (index + 1 < input.size() && input[index + 1] == '(') {
                    error = "command substitution is not supported";
                    return std::nullopt;
                }
                word.push_back('$');
                wordStarted = true;
            } else {
                word.push_back(value);
                wordStarted = true;
            }
            continue;
        }

        if (value == '#' && !wordStarted) {
            while (index + 1 < input.size() && input[index + 1] != '\n') ++index;
            continue;
        }
        if (value == '\n') {
            flush();
            if (!tokens.empty() && tokens.back().kind == TokenKind::Word)
                tokens.push_back({TokenKind::Semicolon, {}});
            continue;
        }
        if (std::isspace(static_cast<unsigned char>(value)) != 0) {
            flush();
            continue;
        }
        if (value == '\'') {
            quote = Quote::Single;
            wordStarted = true;
            continue;
        }
        if (value == '"') {
            quote = Quote::Double;
            wordStarted = true;
            continue;
        }
        if (value == '\\') {
            if (index + 1 >= input.size()) {
                error = "trailing escape in command line";
                return std::nullopt;
            }
            const char escaped = input[++index];
            word.push_back(escaped == '$' ? kLiteralDollar : escaped);
            wordStarted = true;
            continue;
        }
        if (value == '$') {
            if (index + 1 < input.size() && input[index + 1] == '(') {
                error = "command substitution is not supported";
                return std::nullopt;
            }
            word.push_back('$');
            wordStarted = true;
            continue;
        }
        if (value == '`') {
            error = "command substitution is not supported";
            return std::nullopt;
        }
        auto emitOperator = [&](TokenKind kind, size_t consumed = 0) {
            flush();
            tokens.push_back({kind, {}});
            index += consumed;
        };
        if (value == '&') {
            if (index + 1 < input.size() && input[index + 1] == '&') emitOperator(TokenKind::And, 1);
            else {
                error = "background execution is not supported";
                return std::nullopt;
            }
            continue;
        }
        if (value == '|') {
            if (index + 1 < input.size() && input[index + 1] == '|') emitOperator(TokenKind::Or, 1);
            else emitOperator(TokenKind::Pipe);
            continue;
        }
        if (value == ';') { emitOperator(TokenKind::Semicolon); continue; }
        if (value == '<') { emitOperator(TokenKind::Input); continue; }
        if (value == '>') {
            if (index + 1 < input.size() && input[index + 1] == '>') emitOperator(TokenKind::Append, 1);
            else emitOperator(TokenKind::Output);
            continue;
        }
        word.push_back(value);
        wordStarted = true;
    }
    if (quote != Quote::None) {
        error = "unterminated quote in command line";
        return std::nullopt;
    }
    flush();
    return tokens;
}


}  // namespace mosaic::process::detail
