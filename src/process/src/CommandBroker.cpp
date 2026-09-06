/*
 * Mosaic — external command broker implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Runs argv requests through CommandRuntime with bounded captured I/O.
 * Changelog: 2026-08-29 — initial implementation.
 */
#include <mosaic/process/CommandBroker.h>

#include <filesystem>
#include <string>
#include <unordered_map>

namespace mosaic::process {
namespace {

bool pathWithin(const std::filesystem::path& root, const std::filesystem::path& child) {
    auto left = root.begin();
    auto right = child.begin();
    for (; left != root.end(); ++left, ++right) {
        if (right == child.end() || *left != *right) return false;
    }
    return true;
}

bool validEnvKey(std::string_view key) {
    if (key.empty()) return false;
    const auto first = static_cast<unsigned char>(key.front());
    if (!((first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_')) return false;
    for (const unsigned char c : key.substr(1)) {
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return true;
}

}  // namespace

CommandBroker::CommandBroker(CommandRuntime runtime,
                             CommandEnvironment environment)
    : runtime_(std::move(runtime)), baseEnvironment_(std::move(environment)) {}

CommandResult CommandBroker::run(const std::vector<std::string>& arguments,
                                 const CommandEnvironment& childEnvironment,
                                 std::string_view standardInput) const {
    auto environment = childEnvironment;
    return runtime_.runArgv(arguments, environment, standardInput);
}

MosaicCommandBrokerV1 CommandBroker::cABI() {
    return MosaicCommandBrokerV1{
        MOSAIC_COMMAND_BROKER_ABI_V1,
        this,
        &CommandBroker::runC,
    };
}

int CommandBroker::runC(void* context, const MosaicBrokerRequest* request) {
    if (context == nullptr || request == nullptr || request->argc <= 0 ||
        request->argv == nullptr || request->argv[0] == nullptr) return 126;
    auto* broker = static_cast<CommandBroker*>(context);

    std::vector<std::string> arguments;
    arguments.reserve(static_cast<size_t>(request->argc));
    for (int index = 0; index < request->argc; ++index) {
        if (request->argv[index] == nullptr) return 126;
        arguments.emplace_back(request->argv[index]);
    }

    CommandEnvironment environment = broker->baseEnvironment_;
    // Normalize the sandbox root before comparing provider-supplied native
    // paths. On Darwin `/var` and `/tmp` commonly canonicalize through
    // `/private`, and comparing mixed spellings would misclassify an in-root
    // cwd as a guest path and prefix the root twice.
    std::error_code rootError;
    const auto canonicalRoot = std::filesystem::weakly_canonical(environment.root, rootError);
    if (!rootError && !canonicalRoot.empty()) environment.root = canonicalRoot;
    if (request->envp != nullptr) {
        environment.variables.clear();
        for (size_t index = 0; request->envp[index] != nullptr && index < 4096; ++index) {
            const std::string assignment(request->envp[index]);
            const size_t equals = assignment.find('=');
            if (equals == std::string::npos) continue;
            const std::string key = assignment.substr(0, equals);
            if (validEnvKey(key)) environment.variables[key] = assignment.substr(equals + 1);
        }
    }
    if (request->cwd != nullptr && *request->cwd != '\0') {
        // Providers normally return a guest cwd (for example `/src`), but some
        // in-process runtimes must keep a real host cwd so their own filesystem
        // APIs can validate it. Accept that native spelling only when it is
        // already contained by the broker root; otherwise treat an absolute
        // path as guest-root-relative. This prevents double-prefixing the VFS
        // root while keeping arbitrary native paths sandboxed.
        const std::filesystem::path requested(request->cwd);
        std::error_code cwdError;
        const auto canonicalRequested = requested.is_absolute()
            ? std::filesystem::weakly_canonical(requested, cwdError)
            : std::filesystem::path{};
        if (requested.is_absolute() && !cwdError &&
            pathWithin(environment.root, canonicalRequested)) {
            environment.cwd = canonicalRequested;
        } else if (requested.is_absolute()) {
            environment.cwd = environment.root / requested.relative_path();
        } else {
            environment.cwd = environment.cwd / requested;
        }
    }

    const std::string_view input = request->stdin_bytes == nullptr
        ? std::string_view{}
        : std::string_view(static_cast<const char*>(request->stdin_bytes), request->stdin_length);
    const CommandResult result = broker->runtime_.runArgv(arguments, environment, input);

    if (request->write != nullptr) {
        if (!result.stdoutText.empty() &&
            request->write(request->write_context, MOSAIC_BROKER_STDOUT,
                           result.stdoutText.data(), result.stdoutText.size()) != 0) return 74;
        if (!result.stderrText.empty() &&
            request->write(request->write_context, MOSAIC_BROKER_STDERR,
                           result.stderrText.data(), result.stderrText.size()) != 0) return 74;
    }
    return result.exitCode;
}

}  // namespace mosaic::process
