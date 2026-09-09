/*
 * Mosaic — virtual command runtime C bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: process adapter for libc process interposition and session brokers.
 * Changelog:
 * - 2026-08-29: add thread-local current broker for spawn/exec child dispatch.
 * - 2026-08-27: initial synchronous system/popen/pclose bridge.
 */
#include <mosaic/process/CommandBroker.h>
#include <mosaic/process/CommandRuntime.h>
#include <mosaic/process/CommandRuntimeC.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

#if defined(__APPLE__)
#include <crt_externs.h>
#elif defined(_WIN32)
#include <stdlib.h>
#else
extern char** environ;
#endif

namespace mosaic::process {
namespace {

struct BridgeState {
    CommandRuntime runtime;
    std::unordered_map<FILE*, int> streams;
};

thread_local const MosaicCommandBrokerV1* currentBroker = nullptr;

struct BrokerScopeRegistry {
    std::mutex mutex;
    std::unordered_map<const MosaicCommandBrokerV1*, size_t> references;
};

BrokerScopeRegistry& brokerScopeRegistry() {
    static BrokerScopeRegistry registry;
    return registry;
}

void retainProcessBroker(const MosaicCommandBrokerV1* broker) {
    if (broker == nullptr) return;
    auto& registry = brokerScopeRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    ++registry.references[broker];
}

void releaseProcessBroker(const MosaicCommandBrokerV1* broker) {
    if (broker == nullptr) return;
    auto& registry = brokerScopeRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    const auto found = registry.references.find(broker);
    if (found == registry.references.end()) return;
    if (found->second <= 1) registry.references.erase(found);
    else --found->second;
}

const MosaicCommandBrokerV1* inheritedProcessBroker() {
    auto& registry = brokerScopeRegistry();
    std::lock_guard<std::mutex> lock(registry.mutex);
    // A worker thread may inherit a broker only when the process has one
    // unambiguous active UserlandSession. Multiple distinct sessions fail
    // closed instead of risking cross-session command dispatch.
    return registry.references.size() == 1 ? registry.references.begin()->first : nullptr;
}

std::filesystem::path safeCurrentPath() {
    std::error_code error;
    const auto path = std::filesystem::current_path(error);
    return error ? std::filesystem::path(".") : path;
}

char** processEnvironment() {
#if defined(__APPLE__)
    char*** environment = _NSGetEnviron();
    return environment == nullptr ? nullptr : *environment;
#elif defined(_WIN32)
    return _environ;
#else
    return environ;
#endif
}

bool pathContains(const std::filesystem::path& parent, const std::filesystem::path& child) {
    const auto normalizedParent = parent.lexically_normal();
    const auto normalizedChild = child.lexically_normal();
    auto left = normalizedParent.begin();
    auto right = normalizedChild.begin();
    for (; left != normalizedParent.end(); ++left, ++right) {
        if (right == normalizedChild.end() || *left != *right) return false;
    }
    return true;
}

std::string virtualPath(const std::filesystem::path& root,
                        const std::filesystem::path& hostPath) {
    if (!pathContains(root, hostPath)) return "/";
    const auto relative = hostPath.lexically_normal().lexically_relative(root.lexically_normal());
    return relative.empty() || relative == "." ? "/" : "/" + relative.generic_string();
}

CommandEnvironment childEnvironment() {
    CommandEnvironment environment;
    if (char** nativeEnvironment = processEnvironment(); nativeEnvironment != nullptr) {
        for (char** item = nativeEnvironment; *item != nullptr; ++item) {
            const std::string entry(*item);
            const size_t separator = entry.find('=');
            if (separator != std::string::npos)
                environment.variables.emplace(entry.substr(0, separator), entry.substr(separator + 1));
        }
    }

    const std::filesystem::path nativeCwd = safeCurrentPath();
    const auto rootOverride = environment.variables.find("MOSAIC_CLI_ROOT");
    const auto cwdOverride = environment.variables.find("MOSAIC_CLI_CWD");
    const auto nativeHome = environment.variables.find("HOME");

    environment.root = rootOverride != environment.variables.end() && !rootOverride->second.empty()
        ? std::filesystem::path(rootOverride->second)
        : (nativeHome != environment.variables.end() && !nativeHome->second.empty()
               ? std::filesystem::path(nativeHome->second)
               : nativeCwd);
    environment.cwd = cwdOverride != environment.variables.end() && !cwdOverride->second.empty()
        ? std::filesystem::path(cwdOverride->second)
        : nativeCwd;

    std::error_code error;
    const auto canonicalRoot = std::filesystem::weakly_canonical(environment.root, error);
    if (!error) environment.root = canonicalRoot;
    error.clear();
    const auto canonicalCwd = std::filesystem::weakly_canonical(environment.cwd, error);
    if (!error) environment.cwd = canonicalCwd;
    if (!pathContains(environment.root, environment.cwd)) environment.cwd = environment.root;

    environment.variables["HOME"] = "/";
    environment.variables["PWD"] = virtualPath(environment.root, environment.cwd);
    environment.variables["PATH"] = "/.local/bin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin";
    environment.variables["SHELL"] = "/bin/sh";
    return environment;
}

BridgeState& bridgeState() {
    static BridgeState state;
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

extern "C" const MosaicCommandBrokerV1* mosaic_command_broker_set_current(
    const MosaicCommandBrokerV1* broker) {
    const MosaicCommandBrokerV1* previous = mosaic::process::currentBroker;
    if (previous == broker) return previous;
    mosaic::process::releaseProcessBroker(previous);
    mosaic::process::currentBroker = broker;
    mosaic::process::retainProcessBroker(broker);
    return previous;
}

extern "C" const MosaicCommandBrokerV1* mosaic_command_broker_current(void) {
    if (mosaic::process::currentBroker != nullptr) return mosaic::process::currentBroker;
    return mosaic::process::inheritedProcessBroker();
}

extern "C" int mosaic_command_broker_run_current(const MosaicBrokerRequest* request) {
    const MosaicCommandBrokerV1* broker = mosaic_command_broker_current();
    if (broker == nullptr || broker->abi_version != MOSAIC_COMMAND_BROKER_ABI_V1 ||
        broker->run == nullptr || request == nullptr) {
        errno = ENOSYS;
        return -1;
    }
    return broker->run(broker->context, request);
}

extern "C" int mosaic_command_system(const char* command) {
    if (command == nullptr) return 1;
    std::lock_guard<std::mutex> lock(mosaic::process::bridgeMutex());
    auto& state = mosaic::process::bridgeState();
    auto environment = mosaic::process::childEnvironment();
    return mosaic::process::encodeWaitStatus(state.runtime.run(command, environment).exitCode);
}

extern "C" FILE* mosaic_command_popen(const char* command, const char* mode) {
    if (command == nullptr || mode == nullptr || std::strcmp(mode, "r") != 0) {
        errno = EINVAL;
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(mosaic::process::bridgeMutex());
    auto& state = mosaic::process::bridgeState();
    auto environment = mosaic::process::childEnvironment();
    const mosaic::process::CommandResult result = state.runtime.run(command, environment);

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
