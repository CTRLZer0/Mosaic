/*
 * Mosaic — interactive process transport.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded byte-oriented stdin/stdout/stderr transport with terminal
 *         resize, signal and exit-status semantics for virtual processes.
 * Changelog:
 * - 2026-08-29: expose single-stream chunk drain for C/Swift frontends.
 * - 2026-08-29: initial virtual PTY/process transport contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mosaic::process {

enum class ProcessStream : uint8_t {
    Stdout,
    Stderr,
};

enum class ProcessSignal : uint8_t {
    Interrupt,
    Terminate,
    Quit,
    Hangup,
};

enum class ProcessIOStatus : uint8_t {
    Accepted,
    WouldBlock,
    Closed,
    Invalid,
};

struct TerminalSize {
    uint16_t columns = 80;
    uint16_t rows = 24;
    uint16_t pixelWidth = 0;
    uint16_t pixelHeight = 0;

    friend constexpr bool operator==(const TerminalSize&, const TerminalSize&) = default;
};

struct ProcessTransportLimits {
    size_t maxStdinBytes = 256 * 1024;
    size_t maxOutputBytes = 1024 * 1024;
    size_t maxSignals = 64;
};

struct ProcessOutputChunk {
    ProcessStream stream = ProcessStream::Stdout;
    std::string data;
};

/// Thread-safe transport shared by a frontend and an in-process runtime.
///
/// Writes are all-or-none. Returning WouldBlock means the producer must retry
/// after the consumer drains data; interactive output is never silently
/// truncated. Output is queued as ordered stream-tagged chunks so stderr and
/// stdout retain their relative emission order.
class ProcessTransport {
public:
    explicit ProcessTransport(ProcessTransportLimits limits = {});

    ProcessIOStatus writeStdin(std::string_view bytes);
    std::string takeStdin(size_t maxBytes);
    void closeStdin();
    bool stdinClosed() const;
    size_t pendingStdinBytes() const;

    ProcessIOStatus writeOutput(ProcessStream stream, std::string_view bytes);
    std::optional<ProcessOutputChunk> takeOutputChunk(size_t maxBytes);
    std::vector<ProcessOutputChunk> takeOutput(size_t maxBytes);
    size_t pendingOutputBytes() const;

    ProcessIOStatus sendSignal(ProcessSignal signal);
    std::vector<ProcessSignal> takeSignals(size_t maxSignals = static_cast<size_t>(-1));
    size_t pendingSignals() const;

    ProcessIOStatus resize(TerminalSize size);
    TerminalSize terminalSize() const;
    uint64_t resizeGeneration() const;

    bool complete(int exitCode);
    bool completed() const;
    std::optional<int> exitCode() const;

    const ProcessTransportLimits& limits() const { return limits_; }

private:
    ProcessTransportLimits limits_;

    mutable std::mutex mutex_;
    std::string stdinBuffer_;
    size_t stdinOffset_ = 0;
    bool stdinClosed_ = false;

    std::deque<ProcessOutputChunk> output_;
    size_t outputBytes_ = 0;

    std::deque<ProcessSignal> signals_;
    TerminalSize terminalSize_;
    uint64_t resizeGeneration_ = 0;

    bool completed_ = false;
    std::optional<int> exitCode_;
};

}  // namespace mosaic::process
