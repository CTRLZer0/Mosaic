/*
 * Mosaic — ARM32 dyld dependency path resolution.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Dyld32PathResolver.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr size_t kMaximumGuestPathBytes = 4096U;
constexpr size_t kMaximumRunPaths = 64U;
constexpr size_t kMaximumCandidates = 64U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

bool hasEmbeddedNul(std::string_view value) {
    return value.find('\0') != std::string_view::npos;
}

bool tokenMatches(std::string_view value, std::string_view token) {
    if (!value.starts_with(token)) return false;
    return value.size() == token.size() || value[token.size()] == '/';
}

core::Status normalizeAbsolute(std::string_view input, std::string& out) {
    out.clear();
    if (input.empty() || input.front() != '/') {
        return invalid("dyld guest path is not absolute");
    }
    if (input.size() > kMaximumGuestPathBytes || hasEmbeddedNul(input)) {
        return invalid("dyld guest path exceeds safety limits");
    }

    std::vector<std::string_view> components;
    components.reserve(16U);
    size_t cursor = 1U;
    while (cursor <= input.size()) {
        const size_t slash = input.find('/', cursor);
        const size_t end = slash == std::string_view::npos ? input.size() : slash;
        const std::string_view component = input.substr(cursor, end - cursor);
        if (!component.empty() && component != ".") {
            if (component == "..") {
                if (!components.empty()) components.pop_back();
            } else {
                components.push_back(component);
            }
        }
        if (slash == std::string_view::npos) break;
        cursor = slash + 1U;
    }

    out = "/";
    for (size_t index = 0; index < components.size(); ++index) {
        if (out.size() > 1U) out.push_back('/');
        if (components[index].size() > kMaximumGuestPathBytes - out.size()) {
            return invalid("normalized dyld guest path exceeds safety limit");
        }
        out.append(components[index]);
    }
    return core::Status::ok();
}

core::Status directoryOf(std::string_view path, std::string& directory) {
    std::string normalized;
    auto status = normalizeAbsolute(path, normalized);
    if (!status) return status;
    const size_t slash = normalized.find_last_of('/');
    if (slash == 0U) directory = "/";
    else directory = normalized.substr(0U, slash);
    return core::Status::ok();
}

core::Status joinAndNormalize(std::string_view base,
                              std::string_view suffix,
                              std::string& out) {
    std::string combined(base);
    if (combined.empty() || combined.front() != '/') {
        return invalid("dyld path base is not absolute");
    }
    if (!suffix.empty()) {
        if (combined.size() > 1U && combined.back() == '/') combined.pop_back();
        if (suffix.front() != '/') combined.push_back('/');
        combined.append(suffix);
    }
    return normalizeAbsolute(combined, out);
}

core::Status expandTokenPath(std::string_view value,
                             const Dyld32PathContext& context,
                             std::string& out) {
    std::string executableDirectory;
    std::string loaderDirectory;

    if (tokenMatches(value, "@loader_path")) {
        auto status = directoryOf(context.loaderPath, loaderDirectory);
        if (!status) return status;
        return joinAndNormalize(loaderDirectory,
                                value.substr(std::string_view("@loader_path").size()), out);
    }

    if (tokenMatches(value, "@executable_path")) {
        auto status = directoryOf(context.executablePath, executableDirectory);
        if (!status) return status;
        return joinAndNormalize(executableDirectory,
                                value.substr(std::string_view("@executable_path").size()), out);
    }

    if (tokenMatches(value, "@rpath")) {
        return unsupported("nested @rpath expansion is not supported");
    }

    if (!value.empty() && value.front() == '/') {
        return normalizeAbsolute(value, out);
    }

    return unsupported("relative dyld install names are not enabled for Legacy32");
}

core::Status appendUnique(std::string candidate,
                          std::vector<std::string>& out,
                          size_t maximum,
                          const char* overflowMessage) {
    if (candidate.empty()) return invalid("dyld candidate path is empty");
    if (std::find(out.begin(), out.end(), candidate) != out.end()) {
        return core::Status::ok();
    }
    if (out.size() >= maximum) return invalid(overflowMessage);
    out.push_back(std::move(candidate));
    return core::Status::ok();
}

core::Status validateContext(const Dyld32PathContext& context) {
    if (context.runPaths.size() > kMaximumRunPaths) {
        return invalid("dyld LC_RPATH count exceeds safety limit");
    }
    std::string validated;
    auto status = normalizeAbsolute(context.executablePath, validated);
    if (!status) return status;
    return normalizeAbsolute(context.loaderPath, validated);
}

}  // namespace

core::Status Dyld32PathResolver::canonicalGuestPath(std::string_view path,
                                                    std::string& out) {
    return normalizeAbsolute(path, out);
}

core::Status Dyld32PathResolver::expandedRunPaths(
    const Dyld32PathContext& context,
    std::vector<std::string>& out) {
    out.clear();
    auto status = validateContext(context);
    if (!status) return status;

    for (const std::string& runPath : context.runPaths) {
        if (runPath.empty() || runPath.size() > kMaximumGuestPathBytes ||
            hasEmbeddedNul(runPath)) {
            return invalid("LC_RPATH entry is empty or exceeds safety limits");
        }
        if (tokenMatches(runPath, "@rpath")) {
            return unsupported("nested @rpath LC_RPATH entries are not enabled");
        }

        std::string expanded;
        status = expandTokenPath(runPath, context, expanded);
        if (!status) return status;
        status = appendUnique(std::move(expanded), out, kMaximumRunPaths,
                              "expanded dyld runpath count exceeds safety limit");
        if (!status) return status;
    }
    return core::Status::ok();
}

core::Status Dyld32PathResolver::candidates(std::string_view installName,
                                            const Dyld32PathContext& context,
                                            std::vector<std::string>& out) {
    out.clear();
    if (installName.empty() || installName.size() > kMaximumGuestPathBytes ||
        hasEmbeddedNul(installName)) {
        return invalid("dyld install name is empty or exceeds safety limits");
    }
    auto status = validateContext(context);
    if (!status) return status;

    if (!tokenMatches(installName, "@rpath")) {
        std::string candidate;
        status = expandTokenPath(installName, context, candidate);
        if (!status) return status;
        return appendUnique(std::move(candidate), out, kMaximumCandidates,
                            "dyld candidate count exceeds safety limit");
    }

    const std::string_view suffix = installName.substr(std::string_view("@rpath").size());
    std::vector<std::string> runPaths;
    status = expandedRunPaths(context, runPaths);
    if (!status) return status;
    if (runPaths.empty()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "@rpath dependency has no LC_RPATH candidates");
    }

    for (const std::string& runPath : runPaths) {
        std::string candidate;
        status = joinAndNormalize(runPath, suffix, candidate);
        if (!status) return status;
        status = appendUnique(std::move(candidate), out, kMaximumCandidates,
                              "dyld candidate count exceeds safety limit");
        if (!status) return status;
    }

    if (out.empty()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "@rpath dependency produced no candidates");
    }
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
