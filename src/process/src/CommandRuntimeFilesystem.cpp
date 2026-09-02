/*
 * Mosaic — virtual command runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

#include <array>
#include <fstream>
#include <system_error>

namespace mosaic::process::detail {

bool pathPrefix(const std::filesystem::path& parent, const std::filesystem::path& child) {
    auto left = parent.begin();
    auto right = child.begin();
    for (; left != parent.end(); ++left, ++right) {
        if (right == child.end() || *left != *right) return false;
    }
    return true;
}

std::optional<ResolvedEnvironment> normalizedEnvironment(CommandEnvironment& environment,
                                                         std::string& error) {
    std::error_code ec;
    if (environment.root.empty()) {
        error = "command runtime root is not configured";
        return std::nullopt;
    }
    auto root = std::filesystem::weakly_canonical(environment.root, ec);
    if (ec || !std::filesystem::is_directory(root, ec) || ec) {
        error = "command runtime root is not a directory";
        return std::nullopt;
    }
    if (environment.cwd.empty()) environment.cwd = root;
    auto cwd = std::filesystem::weakly_canonical(environment.cwd, ec);
    if (ec || !std::filesystem::is_directory(cwd, ec) || ec || !pathPrefix(root, cwd)) {
        error = "working directory is outside the command runtime root";
        return std::nullopt;
    }
    environment.root = root;
    environment.cwd = cwd;
    return ResolvedEnvironment{std::move(root), std::move(cwd)};
}

std::optional<std::filesystem::path> resolvePath(CommandEnvironment& environment,
                                                 std::string_view guestPath,
                                                 bool mayNotExist,
                                                 std::string& error) {
    const auto normalized = normalizedEnvironment(environment, error);
    if (!normalized.has_value()) return std::nullopt;

    std::filesystem::path requested{std::string(guestPath)};
    std::filesystem::path candidate;
    if (requested.is_absolute()) {
        // Some guest APIs currently expose staged iOS paths while shell-facing
        // paths use the virtual root. Accept an already-host path only when it
        // is itself contained by the configured root; all other absolute paths
        // are interpreted as guest-root-relative.
        candidate = pathPrefix(normalized->root, requested)
            ? requested
            : normalized->root / requested.relative_path();
    } else {
        candidate = normalized->cwd / requested;
    }
    candidate = candidate.lexically_normal();
    if (!pathPrefix(normalized->root, candidate)) {
        error = "path escapes the Mosaic command root";
        return std::nullopt;
    }

    std::error_code ec;
    std::filesystem::path resolved;
    if (!mayNotExist || std::filesystem::exists(candidate, ec)) {
        ec.clear();
        resolved = std::filesystem::weakly_canonical(candidate, ec);
    } else {
        ec.clear();
        const auto parent = std::filesystem::weakly_canonical(candidate.parent_path(), ec);
        if (!ec) resolved = parent / candidate.filename();
    }
    if (ec || resolved.empty() || !pathPrefix(normalized->root, resolved)) {
        error = "path resolves outside the Mosaic command root";
        return std::nullopt;
    }
    return resolved;
}

std::optional<std::filesystem::path> resolveMutationLeaf(
    CommandEnvironment& environment, std::string_view guestPath, std::string& error) {
    std::filesystem::path requested{std::string(guestPath)};
    if (requested.empty() || requested.filename().empty()) {
        error = "invalid destination path";
        return std::nullopt;
    }
    std::filesystem::path parent = requested.parent_path();
    if (parent.empty()) parent = ".";
    const auto resolvedParent = resolvePath(environment, parent.string(), false, error);
    if (!resolvedParent.has_value()) return std::nullopt;
    return (*resolvedParent / requested.filename()).lexically_normal();
}

std::string guestPathFor(CommandEnvironment& environment, const std::filesystem::path& hostPath) {
    std::string error;
    const auto normalized = normalizedEnvironment(environment, error);
    if (!normalized.has_value()) return "/";
    const auto relative = hostPath.lexically_relative(normalized->root);
    if (relative.empty() || relative == ".") return "/";
    return "/" + relative.generic_string();
}

std::optional<std::string> readFileBounded(const std::filesystem::path& path, size_t limit,
                                           std::string& error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        error = "cannot read " + path.string();
        return std::nullopt;
    }
    std::string output;
    std::array<char, 16384> buffer{};
    while (stream) {
        stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto count = stream.gcount();
        if (count <= 0) break;
        if (static_cast<size_t>(count) > limit - output.size()) {
            error = "input exceeds command runtime limit";
            return std::nullopt;
        }
        output.append(buffer.data(), static_cast<size_t>(count));
    }
    return output;
}

bool writeFile(const std::filesystem::path& path, std::string_view contents, bool append,
               std::string& error) {
    std::ofstream stream(path, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    if (!stream || !stream.write(contents.data(), static_cast<std::streamsize>(contents.size()))) {
        error = "cannot write " + path.string();
        return false;
    }
    return true;
}


}  // namespace mosaic::process::detail
