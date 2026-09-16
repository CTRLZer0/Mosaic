/*
 * Mosaic — runtime provider stdio/process helper.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Process-local stdio and child-command bridge used by isolated providers.
 * Changelog:
 * - 2026-08-30: convert in-process libc exit back into a provider return code.
 * - 2026-08-29: publish the session CommandBroker on the provider thread.
 * - 2026-08-29: initial helper.
 */
#pragma once

#include <mosaic/runtime/RuntimeProviderABI.h>
#include <mosaic/process/CommandLimits.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <fcntl.h>
#include <iterator>
#include <csignal>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <thread>
#include <pthread.h>
#include <unistd.h>
#include <vector>

namespace mosaic::runtime::provider {

struct InvocationState {
    std::atomic<bool> stopRequested{false};
    std::atomic<unsigned> pendingSignals{0};
};

class StdioBridge {
public:
    explicit StdioBridge(const MosaicRuntimeHostV1* host, bool deferSignals = false)
        : host_(host), deferSignals_(deferSignals) {}
    ~StdioBridge() { stop(); }

    bool start(InvocationState* state) {
        if (host_ == nullptr || state == nullptr || pipe(stdinPipe_) != 0 ||
            pipe(stdoutPipe_) != 0 || pipe(stderrPipe_) != 0) return false;
#ifdef F_SETNOSIGPIPE
        // Suppress SIGPIPE only on bridge-owned descriptors. Do not change the
        // process-wide disposition inherited by other guest sessions.
        for (int fd : {stdinPipe_[1], stdoutPipe_[1], stderrPipe_[1]}) {
            if (fcntl(fd, F_SETNOSIGPIPE, 1) != 0) return false;
        }
#endif
        saved_[0] = dup(STDIN_FILENO);
        saved_[1] = dup(STDOUT_FILENO);
        saved_[2] = dup(STDERR_FILENO);
        if (saved_[0] < 0 || saved_[1] < 0 || saved_[2] < 0) return false;
        if (dup2(stdinPipe_[0], STDIN_FILENO) < 0 ||
            dup2(stdoutPipe_[1], STDOUT_FILENO) < 0 ||
            dup2(stderrPipe_[1], STDERR_FILENO) < 0) return false;
        // dup2 replaces the descriptor, not libc's FILE state. A previous
        // command can leave stdin at EOF or stdout in an error state; those
        // indicators must not leak into the next invocation.
#ifdef __APPLE__
        // A short-lived consumer (awk with early exit, head, etc.) can also
        // leave read-ahead bytes in FILE's buffer. Those belong to the old pipe.
        fpurge(stdin);
#endif
        clearerr(stdin);
        clearerr(stdout);
        clearerr(stderr);
        close(stdinPipe_[0]); stdinPipe_[0] = -1;
        close(stdoutPipe_[1]); stdoutPipe_[1] = -1;
        close(stderrPipe_[1]); stderrPipe_[1] = -1;
        state_ = state;
        installCommandBroker();
        inputThread_ = std::thread([this] { pumpInput(); });
        stdoutThread_ = std::thread([this] { pumpOutput(stdoutPipe_[0], MOSAIC_PROVIDER_STDOUT_V1); });
        stderrThread_ = std::thread([this] { pumpOutput(stderrPipe_[0], MOSAIC_PROVIDER_STDERR_V1); });
        controlThread_ = std::thread([this] { pumpControl(); });
        return true;
    }

    void stop() {
        if (stopped_.exchange(true)) return;
        // Restoring stdin closes the bridge reader and wakes a writer blocked
        // on a full pipe. Only the input thread owns/closes its write end; do
        // not close and recycle that descriptor underneath a concurrent write.
        fflush(nullptr);
        if (saved_[0] >= 0) { dup2(saved_[0], STDIN_FILENO); close(saved_[0]); saved_[0] = -1; }
        if (saved_[1] >= 0) { dup2(saved_[1], STDOUT_FILENO); close(saved_[1]); saved_[1] = -1; }
        if (saved_[2] >= 0) { dup2(saved_[2], STDERR_FILENO); close(saved_[2]); saved_[2] = -1; }
        // dup2 above closes the provider-side stdout/stderr write ends. Drain
        // their read ends to EOF before closing them so short-lived tools do
        // not lose their final output.
        join(inputThread_); join(stdoutThread_); join(stderrThread_); join(controlThread_);
        for (auto* descriptors : {stdinPipe_, stdoutPipe_, stderrPipe_}) {
            for (int index = 0; index < 2; ++index) {
                if (descriptors[index] >= 0) close(descriptors[index]);
                descriptors[index] = -1;
            }
        }
        restoreCommandBroker();
    }

private:
    using BrokerSetter = const MosaicCommandBrokerV1* (*)(const MosaicCommandBrokerV1*);

    static void join(std::thread& thread) { if (thread.joinable()) thread.join(); }

    void installCommandBroker() {
        if (host_->command_broker == nullptr) return;
        setter_ = reinterpret_cast<BrokerSetter>(dlsym(RTLD_DEFAULT, "mosaic_command_broker_set_current"));
        if (setter_ != nullptr) previousBroker_ = setter_(host_->command_broker);
    }

    void restoreCommandBroker() {
        if (setter_ != nullptr) {
            setter_(previousBroker_);
            setter_ = nullptr;
            previousBroker_ = nullptr;
        }
    }

    void pumpInput() {
        // A provider may stop consuming stdin before the host finishes
        // forwarding it. POSIX write(2) would otherwise deliver SIGPIPE and
        // terminate the entire Mosaic host. Block SIGPIPE on this pump thread
        // so the failed write is reported as EPIPE and remains invocation-local.
        sigset_t blockedSignals;
        sigemptyset(&blockedSignals);
        sigaddset(&blockedSignals, SIGPIPE);
        (void)pthread_sigmask(SIG_BLOCK, &blockedSignals, nullptr);
        struct InputOwner {
            int& fd;
            ~InputOwner() { if (fd >= 0) close(fd); fd = -1; }
        } owner{stdinPipe_[1]};
        std::vector<unsigned char> buffer(16 * 1024);
        while (!stopped_.load()) {
            const size_t count = host_->read_stdin(host_->context, buffer.data(), buffer.size());
            if (count > buffer.size()) {
                state_->stopRequested.store(true);
                return;
            }
            if (count != 0) {
                size_t offset = 0;
                while (offset < count && !stopped_.load()) {
                    const ssize_t written = write(stdinPipe_[1], buffer.data() + offset, count - offset);
                    if (written < 0 && errno == EINTR) continue;
                    if (written <= 0) return;
                    offset += static_cast<size_t>(written);
                }
                continue;
            }
            if (host_->stdin_closed(host_->context)) {
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }

    void pumpOutput(int& fd, MosaicProviderStreamV1 stream) {
        struct OutputOwner {
            int& fd;
            ~OutputOwner() { if (fd >= 0) close(fd); fd = -1; }
        } owner{fd};
        std::vector<unsigned char> buffer(16 * 1024);
        while (true) {
            const ssize_t count = read(fd, buffer.data(), buffer.size());
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) return;
            size_t offset = 0;
            while (offset < static_cast<size_t>(count)) {
                const int status = host_->write_output(
                    host_->context, stream, buffer.data() + offset,
                    static_cast<size_t>(count) - offset);
                if (status == 0) { offset = static_cast<size_t>(count); continue; }
                if (status < 0 || stopped_.load()) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }

    void pumpControl() {
        MosaicProviderSignalV1 signals[8];
        while (!stopped_.load()) {
            const size_t count = host_->take_signals(host_->context, signals, 8);
            if (count > std::size(signals)) {
                state_->stopRequested.store(true);
                return;
            }
            for (size_t index = 0; index < count; ++index) {
                if (deferSignals_) {
                    int signal = 0;
                    switch (signals[index]) {
                        case MOSAIC_PROVIDER_INTERRUPT_V1: signal = SIGINT; break;
                        case MOSAIC_PROVIDER_TERMINATE_V1: signal = SIGTERM; break;
                        case MOSAIC_PROVIDER_QUIT_V1: signal = SIGQUIT; break;
                        case MOSAIC_PROVIDER_HANGUP_V1: signal = SIGHUP; break;
                    }
                    if (signal != 0) state_->pendingSignals.fetch_or(1u << signal);
                    continue;
                }
                switch (signals[index]) {
                    case MOSAIC_PROVIDER_INTERRUPT_V1: raise(SIGINT); break;
                    case MOSAIC_PROVIDER_TERMINATE_V1: state_->stopRequested.store(true); raise(SIGTERM); break;
                    case MOSAIC_PROVIDER_QUIT_V1: raise(SIGQUIT); break;
                    case MOSAIC_PROVIDER_HANGUP_V1: raise(SIGHUP); break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }

    const MosaicRuntimeHostV1* host_ = nullptr;
    bool deferSignals_ = false;
    InvocationState* state_ = nullptr;
    std::atomic<bool> stopped_{false};
    int stdinPipe_[2]{-1, -1};
    int stdoutPipe_[2]{-1, -1};
    int stderrPipe_[2]{-1, -1};
    int saved_[3]{-1, -1, -1};
    std::thread inputThread_;
    std::thread stdoutThread_;
    std::thread stderrThread_;
    std::thread controlThread_;
    BrokerSetter setter_ = nullptr;
    const MosaicCommandBrokerV1* previousBroker_ = nullptr;
};

inline int runCatchingProcessExit(int (*fn)(void*), void* context) {
    using RunFn = int (*)(int (*)(void*), void*);
    static RunFn run = nullptr;
    static bool resolved = false;
    if (!resolved) {
        run = reinterpret_cast<RunFn>(dlsym(RTLD_DEFAULT, "mosaic_embedded_exit_run"));
        resolved = true;
    }
    if (run != nullptr) return run(fn, context);
    return fn(context);
}

constexpr int kMaximumProviderArguments = static_cast<int>(MOSAIC_COMMAND_MAX_VECTOR_ENTRIES);
constexpr size_t kMaximumProviderEnvironmentEntries = MOSAIC_COMMAND_MAX_VECTOR_ENTRIES;
constexpr size_t kMaximumProviderEntryBytes = MOSAIC_COMMAND_MAX_ENTRY_BYTES;
constexpr size_t kMaximumProviderRequestTextBytes = MOSAIC_COMMAND_MAX_TEXT_BYTES;
constexpr size_t kMaximumProviderCwdBytes = MOSAIC_COMMAND_MAX_CWD_BYTES;

struct ValidatedRequest {
    std::vector<std::string> arguments;
    std::vector<std::string> environment;
    std::string cwd;
    int terminal = 0;
};

inline bool copyBoundedRequestString(const char* value, size_t maximumBytes,
                                     size_t& remainingBudget, std::string& output) {
    if (value == nullptr || remainingBudget == 0) return false;
    const size_t limit = std::min(maximumBytes, remainingBudget);
    const size_t length = strnlen(value, limit + 1);
    if (length > limit) return false;
    output.assign(value, length);
    remainingBudget -= length;
    return true;
}

inline bool validateRequest(const MosaicRuntimeRequestV1* request, ValidatedRequest& output) {
    if (request == nullptr || request->argc <= 0 ||
        request->argc > kMaximumProviderArguments || request->argv == nullptr) return false;

    ValidatedRequest validated;
    validated.terminal = request->terminal;
    validated.arguments.reserve(static_cast<size_t>(request->argc));
    size_t textBudget = kMaximumProviderRequestTextBytes;
    for (int index = 0; index < request->argc; ++index) {
        std::string argument;
        if (!copyBoundedRequestString(request->argv[index], kMaximumProviderEntryBytes,
                                      textBudget, argument)) return false;
        validated.arguments.push_back(std::move(argument));
    }
    if (request->cwd != nullptr &&
        !copyBoundedRequestString(request->cwd, kMaximumProviderCwdBytes,
                                  textBudget, validated.cwd)) return false;

    if (request->envp != nullptr) {
        bool terminated = false;
        validated.environment.reserve(64);
        for (size_t index = 0; index < kMaximumProviderEnvironmentEntries; ++index) {
            const char* entry = request->envp[index];
            if (entry == nullptr) { terminated = true; break; }
            std::string assignment;
            if (!copyBoundedRequestString(entry, kMaximumProviderEntryBytes,
                                          textBudget, assignment)) return false;
            validated.environment.push_back(std::move(assignment));
        }
        if (!terminated) return false;
    }
    output = std::move(validated);
    return true;
}

inline bool validHostABI(const MosaicRuntimeHostV1* host) {
    return host != nullptr && host->abi_version == MOSAIC_RUNTIME_PROVIDER_ABI_V1 &&
           host->read_stdin != nullptr && host->stdin_closed != nullptr &&
           host->write_output != nullptr && host->take_signals != nullptr &&
           host->terminal_size != nullptr && host->set_invocation_context != nullptr;
}

inline std::vector<char*> mutableArgv(const ValidatedRequest& request,
                                      std::vector<std::string>& storage) {
    storage = request.arguments;
    std::vector<char*> result;
    result.reserve(storage.size() + 1);
    for (auto& value : storage) result.push_back(value.data());
    result.push_back(nullptr);
    return result;
}

inline bool applyEnvironment(const ValidatedRequest& request) {
    if (!request.cwd.empty() && chdir(request.cwd.c_str()) != 0) return false;
    for (const auto& assignment : request.environment) {
        const size_t equals = assignment.find('=');
        if (equals == std::string::npos || equals == 0) continue;
        const std::string key = assignment.substr(0, equals);
        if (setenv(key.c_str(), assignment.c_str() + equals + 1, 1) != 0) return false;
    }
    return true;
}

}  // namespace mosaic::runtime::provider
