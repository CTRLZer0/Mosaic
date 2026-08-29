/*
 * Mosaic — runtime provider stdio helper.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Process-local stdio bridge used inside an isolated runner provider.
 * Changelog: 2026-08-29 — initial helper.
 */
#pragma once

#include <mosaic/runtime/RuntimeProviderABI.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstring>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace mosaic::runtime::provider {

struct InvocationState {
    std::atomic<bool> stopRequested{false};
};

class StdioBridge {
public:
    explicit StdioBridge(const MosaicRuntimeHostV1* host) : host_(host) {}
    ~StdioBridge() { stop(); }

    bool start(InvocationState* state) {
        if (host_ == nullptr || state == nullptr || pipe(stdinPipe_) != 0 ||
            pipe(stdoutPipe_) != 0 || pipe(stderrPipe_) != 0) return false;
        saved_[0] = dup(STDIN_FILENO);
        saved_[1] = dup(STDOUT_FILENO);
        saved_[2] = dup(STDERR_FILENO);
        if (saved_[0] < 0 || saved_[1] < 0 || saved_[2] < 0) return false;
        if (dup2(stdinPipe_[0], STDIN_FILENO) < 0 ||
            dup2(stdoutPipe_[1], STDOUT_FILENO) < 0 ||
            dup2(stderrPipe_[1], STDERR_FILENO) < 0) return false;
        close(stdinPipe_[0]); stdinPipe_[0] = -1;
        close(stdoutPipe_[1]); stdoutPipe_[1] = -1;
        close(stderrPipe_[1]); stderrPipe_[1] = -1;
        state_ = state;
        inputThread_ = std::thread([this] { pumpInput(); });
        stdoutThread_ = std::thread([this] { pumpOutput(stdoutPipe_[0], MOSAIC_PROVIDER_STDOUT_V1); });
        stderrThread_ = std::thread([this] { pumpOutput(stderrPipe_[0], MOSAIC_PROVIDER_STDERR_V1); });
        controlThread_ = std::thread([this] { pumpControl(); });
        return true;
    }

    void stop() {
        if (stopped_.exchange(true)) return;
        if (stdinPipe_[1] >= 0) { close(stdinPipe_[1]); stdinPipe_[1] = -1; }
        fflush(nullptr);
        if (saved_[0] >= 0) { dup2(saved_[0], STDIN_FILENO); close(saved_[0]); saved_[0] = -1; }
        if (saved_[1] >= 0) { dup2(saved_[1], STDOUT_FILENO); close(saved_[1]); saved_[1] = -1; }
        if (saved_[2] >= 0) { dup2(saved_[2], STDERR_FILENO); close(saved_[2]); saved_[2] = -1; }
        if (stdoutPipe_[0] >= 0) { close(stdoutPipe_[0]); stdoutPipe_[0] = -1; }
        if (stderrPipe_[0] >= 0) { close(stderrPipe_[0]); stderrPipe_[0] = -1; }
        join(inputThread_); join(stdoutThread_); join(stderrThread_); join(controlThread_);
    }

private:
    static void join(std::thread& thread) { if (thread.joinable()) thread.join(); }

    void pumpInput() {
        std::vector<unsigned char> buffer(16 * 1024);
        while (!stopped_.load()) {
            const size_t count = host_->read_stdin(host_->context, buffer.data(), buffer.size());
            if (count != 0) {
                size_t offset = 0;
                while (offset < count && !stopped_.load()) {
                    const ssize_t written = write(stdinPipe_[1], buffer.data() + offset, count - offset);
                    if (written <= 0) return;
                    offset += static_cast<size_t>(written);
                }
                continue;
            }
            if (host_->stdin_closed(host_->context)) {
                close(stdinPipe_[1]); stdinPipe_[1] = -1;
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }

    void pumpOutput(int fd, MosaicProviderStreamV1 stream) {
        std::vector<unsigned char> buffer(16 * 1024);
        while (!stopped_.load()) {
            const ssize_t count = read(fd, buffer.data(), buffer.size());
            if (count <= 0) return;
            size_t offset = 0;
            while (offset < static_cast<size_t>(count) && !stopped_.load()) {
                const int status = host_->write_output(
                    host_->context, stream, buffer.data() + offset,
                    static_cast<size_t>(count) - offset);
                if (status == 0) { offset = static_cast<size_t>(count); continue; }
                if (status < 0) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }

    void pumpControl() {
        MosaicProviderSignalV1 signals[8];
        while (!stopped_.load()) {
            const size_t count = host_->take_signals(host_->context, signals, 8);
            for (size_t index = 0; index < count; ++index) {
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
};

inline std::vector<char*> mutableArgv(const MosaicRuntimeRequestV1* request,
                                      std::vector<std::string>& storage) {
    storage.reserve(static_cast<size_t>(request->argc));
    for (int index = 0; index < request->argc; ++index) storage.emplace_back(request->argv[index]);
    std::vector<char*> result;
    result.reserve(storage.size() + 1);
    for (auto& value : storage) result.push_back(value.data());
    result.push_back(nullptr);
    return result;
}

inline void applyEnvironment(const MosaicRuntimeRequestV1* request) {
    if (request->cwd != nullptr) (void)chdir(request->cwd);
    if (request->envp == nullptr) return;
    for (const char* const* entry = request->envp; *entry != nullptr; ++entry) {
        const char* equals = std::strchr(*entry, '=');
        if (equals == nullptr) continue;
        std::string key(*entry, static_cast<size_t>(equals - *entry));
        setenv(key.c_str(), equals + 1, 1);
    }
}

}  // namespace mosaic::runtime::provider
