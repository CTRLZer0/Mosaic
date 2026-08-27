/*
 * Mosaic — virtual command runtime C bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: process-global adapter for system(), popen() and pclose() interposition.
 * Changelog: 2026-08-27 — initial synchronous read-only process bridge.
 */
#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/CommandRuntimeC.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

#if defined(__APPLE__)
#include <crt_externs.h>
#else
extern char** environ;
#endif

namespace mosaic::process {
namespace {

struct BridgeState {
    CommandRuntime runtime;
    CommandEnvironment environment;
    std::unordered_map<FILE*, int> streams;
};

std::filesystem::path safeCurrentPath() {
    std::error_code error;
    const auto path = std::filesystem::current_path(error);
    return error ? std::filesystem::path(".") : path;
}

char** processEnvironment() {
#if defined(__APPLE__)
    char*** environment = _NSGetEnviron();
    return environment == nullptr ? nullptr : *environment;
#else
    return environ;
#endif
}

BridgeState makeBridgeState() {
    BridgeState state;
    if (char** environment = processEnvironment(); environment != nullptr) {
        for (char** item = environment; *item != nullptr; ++item) {
            const std::string entry(*item);
            const size_t separator = entry.find('=');
            if (separator != std::string::npos) {
                state.environment.variables.emplace(entry.substr(0, separator),
                                                    entry.substr(separator + 1));
            }
        }
    }

    const auto rootOverride = state.environment.variables.find("MOSAIC_CLI_ROOT");
    const auto home = state.environment.variables.find("HOME");
    const std::filesystem::path current = safeCurrentPath();
    state.environment.root = rootOverride != state.environment.variables.end() && !rootOverride->second.empty()
        ? std::filesystem::path(rootOverride->second)
        : (home != state.environment.variables.end() && !home->second.empty()
               ? std::filesystem::path(home->second)
               : current);
    state.environment.cwd = current;
    state.environment.variables.try_emplace("HOME", state.environment.root.string());
    state.environment.variables.try_emplace("PATH", "/usr/bin:/bin:/usr/sbin:/sbin");
    state.environment.variables.try_emplace("SHELL", "/bin/sh");
    return state;
}

BridgeState& bridgeState() {
    static BridgeState state = makeBridgeState();
    return state;
}

std::mutex& bridgeMutex() {
    static std::mutex mutex;
    return mutex;
}

int encodeWaitStatus(int exitCode) {
    return std::clamp(exitCode, 0, 255) << 8;
}

}  // namespace
}  // namespace mosaic::process

extern "C" int mosaic_command_system(const char* command) {
    if (command == nullptr) return 1;
    std::lock_guard<std::mutex> lock(mosaic::process::bridgeMutex());
    auto& state = mosaic::process::bridgeState();
    return mosaic::process::encodeWaitStatus(state.runtime.run(command, state.environment).exitCode);
}

extern "C" FILE* mosaic_command_popen(const char* command, const char* mode) {
    if (command == nullptr || mode == nullptr || std::strcmp(mode, "r") != 0) {
        errno = EINVAL;
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(mosaic::process::bridgeMutex());
    auto& state = mosaic::process::bridgeState();
    const mosaic::process::CommandResult result = state.runtime.run(command, state.environment);

    FILE* stream = std::tmpfile();
    if (stream == nullptr) return nullptr;
    if (!result.stdoutText.empty()) {
        const size_t written = std::fwrite(result.stdoutText.data(), 1, result.stdoutText.size(), stream);
        if (written != result.stdoutText.size()) {
            const int savedErrno = errno == 0 ? EIO : errno;
            std::fclose(stream);
            errno = savedErrno;
            return nullptr;
        }
    }
    std::rewind(stream);
    state.streams.emplace(stream, result.exitCode);
    return stream;
}

extern "C" int mosaic_command_pclose(FILE* stream) {
    if (stream == nullptr) {
        errno = EINVAL;
        return -1;
    }
    std::lock_guard<std::mutex> lock(mosaic::process::bridgeMutex());
    auto& state = mosaic::process::bridgeState();
    const auto found = state.streams.find(stream);
    if (found == state.streams.end()) {
        errno = ECHILD;
        return -1;
    }
    const int status = mosaic::process::encodeWaitStatus(found->second);
    state.streams.erase(found);
    return std::fclose(stream) == 0 ? status : -1;
}
