/*
 * Mosaic — POSIX shell runtime provider.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: RuntimeProviderABI wrapper around the mvdan/sh Go c-archive. Shell
 *         syntax executes in-process; external commands cross MosaicCommandBroker.
 * Changelog:
 * - 2026-08-30: return from Go/os.Exit instead of terminating the Mosaic host.
 * - 2026-08-29: initial provider.
 */
#include <mosaic/runtime/RuntimeProviderABI.h>
#include "../common/MosaicProviderStdio.h"

#include <atomic>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <string>
#include <vector>
#include <unistd.h>

extern "C" int mosaic_posix_shell_run(const char* source,
                                       const char* sourceName,
                                       const char* dir,
                                       int dialect,
                                       int argc,
                                       char** argv,
                                       int envc,
                                       char** envp,
                                       struct MosaicCommandBrokerV1* broker,
                                       void* invocation);

extern "C" int mosaic_posix_shell_take_signal(void* invocation) {
    auto* state = static_cast<mosaic::runtime::provider::InvocationState*>(invocation);
    if (state == nullptr) return 0;
    for (int signal : {SIGHUP, SIGINT, SIGQUIT, SIGTERM}) {
        const unsigned bit = 1u << signal;
        if (state->pendingSignals.fetch_and(~bit) & bit) return signal;
    }
    return 0;
}

#ifndef MOSAIC_POSIX_SHELL_VERSION
#define MOSAIC_POSIX_SHELL_VERSION "3.14.0"
#endif

namespace {
using namespace mosaic::runtime::provider;
std::atomic<InvocationState*> activeInvocation{nullptr};

std::string hostScriptPath(std::string_view sourceName) {
    const std::filesystem::path requested{std::string(sourceName)};
    if (!requested.is_absolute()) return std::string(sourceName);
    const char* rootValue = getenv("MOSAIC_CLI_ROOT");
    if (rootValue == nullptr || rootValue[0] != '/') return std::string(sourceName);
    const std::filesystem::path root = std::filesystem::path(rootValue).lexically_normal();
    const std::filesystem::path normalized = requested.lexically_normal();
    auto left = root.begin();
    auto right = normalized.begin();
    bool inside = true;
    for (; left != root.end(); ++left, ++right) {
        if (right == normalized.end() || *left != *right) { inside = false; break; }
    }
    if (inside) return normalized.string();
    return (root / normalized.relative_path()).lexically_normal().string();
}

bool readAllStdin(std::string& output) {
    char buffer[16 * 1024];
    while (true) {
        const ssize_t count = read(STDIN_FILENO, buffer, sizeof(buffer));
        if (count == 0) return true;
        if (count < 0) return false;
        if (output.size() + static_cast<size_t>(count) > 16 * 1024 * 1024) return false;
        output.append(buffer, static_cast<size_t>(count));
    }
}

int runShell(const MosaicRuntimeRequestV1* request,
             const MosaicRuntimeHostV1* host) {
    if (request == nullptr || host == nullptr || request->argc <= 0 ||
        host->abi_version != MOSAIC_RUNTIME_PROVIDER_ABI_V1 ||
        host->command_broker == nullptr) {
        return 126;
    }

    InvocationState state;
    InvocationState* expected = nullptr;
    if (!activeInvocation.compare_exchange_strong(expected, &state)) return 125;
    host->set_invocation_context(host->context, &state);
    applyEnvironment(request);

    StdioBridge stdio(host, true);
    if (!stdio.start(&state)) {
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 126;
    }

    std::string source;
    std::string sourceName = "stdin";
    int shellDialect = 0; // 0 = POSIX, 1 = Bash
    int shellArgumentOffset = 1;
    if (request->argc >= 2 && request->argv[1] != nullptr &&
        std::string_view(request->argv[1]) == "--mosaic-dialect=bash") {
        shellDialect = 1;
        shellArgumentOffset = 2;
    }
    int parameterOffset = shellArgumentOffset;
    if (request->argc >= shellArgumentOffset + 2 &&
        std::string_view(request->argv[shellArgumentOffset]) == "-c") {
        source = request->argv[shellArgumentOffset + 1] != nullptr
            ? request->argv[shellArgumentOffset + 1] : "";
        sourceName = "-c";
        parameterOffset = shellArgumentOffset + 2;
    } else if (request->argc > shellArgumentOffset) {
        sourceName = request->argv[shellArgumentOffset] != nullptr
            ? request->argv[shellArgumentOffset] : "script";
        std::ifstream input(hostScriptPath(sourceName), std::ios::binary);
        if (!input) {
            std::fprintf(stderr, "sh: cannot open %s\n", sourceName.c_str());
            stdio.stop();
            host->set_invocation_context(host->context, nullptr);
            activeInvocation.store(nullptr);
            return 1;
        }
        source.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        if (source.size() > 16 * 1024 * 1024) {
            std::fprintf(stderr, "sh: script exceeds 16 MiB\n");
            stdio.stop();
            host->set_invocation_context(host->context, nullptr);
            activeInvocation.store(nullptr);
            return 75;
        }
        parameterOffset = shellArgumentOffset + 1;
    } else if (!readAllStdin(source)) {
        std::fprintf(stderr, "sh: failed to read bounded stdin script\n");
        stdio.stop();
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 74;
    }

    std::vector<std::string> parameterStorage;
    for (int index = parameterOffset; index < request->argc; ++index) {
        if (request->argv[index] != nullptr) parameterStorage.emplace_back(request->argv[index]);
    }
    std::vector<char*> parameters;
    parameters.reserve(parameterStorage.size());
    for (auto& value : parameterStorage) parameters.push_back(value.data());

    std::vector<std::string> environmentStorage;
    if (request->envp != nullptr) {
        for (const char* const* entry = request->envp; *entry != nullptr; ++entry) {
            environmentStorage.emplace_back(*entry);
        }
    }
    std::vector<char*> environment;
    environment.reserve(environmentStorage.size());
    for (auto& value : environmentStorage) environment.push_back(value.data());

    auto* broker = const_cast<MosaicCommandBrokerV1*>(host->command_broker);
    struct ShellCall {
        const char* source;
        const char* sourceName;
        const char* dir;
        int dialect;
        int argc;
        char** argv;
        int envc;
        char** envp;
        MosaicCommandBrokerV1* broker;
        InvocationState* invocation;
    } call{
        source.c_str(), sourceName.c_str(), request->cwd, shellDialect,
        static_cast<int>(parameters.size()), parameters.data(),
        static_cast<int>(environment.size()), environment.data(), broker, &state
    };
    const int result = runCatchingProcessExit([](void* context) -> int {
        auto* shell = static_cast<ShellCall*>(context);
        return mosaic_posix_shell_run(
            shell->source, shell->sourceName, shell->dir, shell->dialect,
            shell->argc, shell->argv, shell->envc, shell->envp, shell->broker, shell->invocation);
    }, &call);

    stdio.stop();
    host->set_invocation_context(host->context, nullptr);
    activeInvocation.store(nullptr);
    return result;
}

void stopShell(void* context) {
    auto* state = static_cast<InvocationState*>(context);
    if (state != nullptr) state->pendingSignals.fetch_or(1u << SIGTERM);
}

const MosaicRuntimeProviderV1 provider{
    MOSAIC_RUNTIME_PROVIDER_ABI_V1,
    "org.mosaic.runtime.posix-shell",
    MOSAIC_POSIX_SHELL_VERSION,
    (1ull << 0) | (1ull << 2) | (1ull << 3),
    runShell,
    stopShell,
};
}  // namespace

extern "C" const MosaicRuntimeProviderV1* mosaic_runtime_provider_v1(void) {
    return &provider;
}
