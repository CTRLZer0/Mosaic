/*
 * Mosaic — interactive process transport implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Thread-safe bounded byte queues and virtual terminal control state.
 * Changelog:
 * - 2026-08-29: add single-stream chunk drain for language/UI bridges.
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/process/ProcessTransport.h>

#include <algorithm>

namespace mosaic::process {

ProcessTransport::ProcessTransport(ProcessTransportLimits limits) : limits_(limits) {
    limits_.maxStdinBytes = std::max<size_t>(1, limits_.maxStdinBytes);
    limits_.maxOutputBytes = std::max<size_t>(1, limits_.maxOutputBytes);
    limits_.maxSignals = std::max<size_t>(1, limits_.maxSignals);
}

ProcessIOStatus ProcessTransport::writeStdin(std::string_view bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (completed_ || stdinClosed_) return ProcessIOStatus::Closed;
    if (bytes.empty()) return ProcessIOStatus::Accepted;
    const size_t pending = stdinBuffer_.size() - stdinOffset_;
    if (bytes.size() > limits_.maxStdinBytes - std::min(pending, limits_.maxStdinBytes)) {
        return ProcessIOStatus::WouldBlock;
    }
    if (stdinOffset_ != 0 && pending == 0) {
        stdinBuffer_.clear();
        stdinOffset_ = 0;
    } else if (stdinOffset_ != 0 && stdinOffset_ >= stdinBuffer_.size() / 2) {
        stdinBuffer_.erase(0, stdinOffset_);
        stdinOffset_ = 0;
    }
    stdinBuffer_.append(bytes.data(), bytes.size());
    return ProcessIOStatus::Accepted;
}

std::string ProcessTransport::takeStdin(size_t maxBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t pending = stdinBuffer_.size() - stdinOffset_;
    const size_t count = std::min(maxBytes, pending);
    if (count == 0) return {};
    std::string result(stdinBuffer_.data() + stdinOffset_, count);
    stdinOffset_ += count;
    if (stdinOffset_ == stdinBuffer_.size()) {
        stdinBuffer_.clear();
        stdinOffset_ = 0;
    }
    return result;
}

void ProcessTransport::closeStdin() {
    std::lock_guard<std::mutex> lock(mutex_);
    stdinClosed_ = true;
}

bool ProcessTransport::stdinClosed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stdinClosed_;
}

size_t ProcessTransport::pendingStdinBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stdinBuffer_.size() - stdinOffset_;
}

ProcessIOStatus ProcessTransport::writeOutput(ProcessStream stream, std::string_view bytes) {
    if (stream != ProcessStream::Stdout && stream != ProcessStream::Stderr) {
        return ProcessIOStatus::Invalid;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (completed_) return ProcessIOStatus::Closed;
    if (bytes.empty()) return ProcessIOStatus::Accepted;
    if (bytes.size() > limits_.maxOutputBytes - std::min(outputBytes_, limits_.maxOutputBytes)) {
        return ProcessIOStatus::WouldBlock;
    }
    if (!output_.empty() && output_.back().stream == stream) {
        output_.back().data.append(bytes.data(), bytes.size());
    } else {
        output_.push_back(ProcessOutputChunk{stream, std::string(bytes)});
    }
    outputBytes_ += bytes.size();
    return ProcessIOStatus::Accepted;
}

std::optional<ProcessOutputChunk> ProcessTransport::takeOutputChunk(size_t maxBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (maxBytes == 0 || output_.empty()) return std::nullopt;
    ProcessOutputChunk& front = output_.front();
    const size_t count = std::min(maxBytes, front.data.size());
    ProcessOutputChunk result{front.stream, front.data.substr(0, count)};
    outputBytes_ -= count;
    if (count == front.data.size()) {
        output_.pop_front();
    } else {
        front.data.erase(0, count);
    }
    return result;
}

std::vector<ProcessOutputChunk> ProcessTransport::takeOutput(size_t maxBytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ProcessOutputChunk> result;
    size_t remaining = maxBytes;
    while (remaining != 0 && !output_.empty()) {
        ProcessOutputChunk& front = output_.front();
        const size_t count = std::min(remaining, front.data.size());
        result.push_back(ProcessOutputChunk{front.stream, front.data.substr(0, count)});
        outputBytes_ -= count;
        remaining -= count;
        if (count == front.data.size()) {
            output_.pop_front();
        } else {
            front.data.erase(0, count);
        }
    }
    return result;
}

size_t ProcessTransport::pendingOutputBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return outputBytes_;
}

ProcessIOStatus ProcessTransport::sendSignal(ProcessSignal signal) {
    switch (signal) {
        case ProcessSignal::Interrupt:
        case ProcessSignal::Terminate:
        case ProcessSignal::Quit:
        case ProcessSignal::Hangup:
            break;
        default:
            return ProcessIOStatus::Invalid;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (completed_) return ProcessIOStatus::Closed;
    if (signals_.size() >= limits_.maxSignals) return ProcessIOStatus::WouldBlock;
    signals_.push_back(signal);
    return ProcessIOStatus::Accepted;
}

std::vector<ProcessSignal> ProcessTransport::takeSignals(size_t maxSignals) {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t count = std::min(maxSignals, signals_.size());
    std::vector<ProcessSignal> result;
    result.reserve(count);
    for (size_t index = 0; index < count; ++index) {
        result.push_back(signals_.front());
        signals_.pop_front();
    }
    return result;
}

size_t ProcessTransport::pendingSignals() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return signals_.size();
}

ProcessIOStatus ProcessTransport::resize(TerminalSize size) {
    if (size.columns == 0 || size.rows == 0) return ProcessIOStatus::Invalid;
    std::lock_guard<std::mutex> lock(mutex_);
    if (completed_) return ProcessIOStatus::Closed;
    if (terminalSize_ != size) {
        terminalSize_ = size;
        ++resizeGeneration_;
    }
    return ProcessIOStatus::Accepted;
}

TerminalSize ProcessTransport::terminalSize() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return terminalSize_;
}

uint64_t ProcessTransport::resizeGeneration() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return resizeGeneration_;
}

bool ProcessTransport::complete(int exitCode) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (completed_) return false;
    completed_ = true;
    stdinClosed_ = true;
    exitCode_ = exitCode;
    return true;
}

bool ProcessTransport::completed() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return completed_;
}

std::optional<int> ProcessTransport::exitCode() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return exitCode_;
}

}  // namespace mosaic::process
