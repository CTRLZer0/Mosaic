/*
 * Mosaic — interactive process transport C bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Opaque ownership and enum/data conversion for the transport C ABI.
 * Changelog:
 * - 2026-08-29: make zero-length writes safe with NULL data pointers.
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/process/ProcessTransportC.h>

#include <mosaic/process/ProcessTransport.h>

#include <cstring>
#include <memory>
#include <new>
#include <string_view>

using mosaic::process::ProcessIOStatus;
using mosaic::process::ProcessSignal;
using mosaic::process::ProcessStream;
using mosaic::process::ProcessTransport;
using mosaic::process::ProcessTransportLimits;
using mosaic::process::TerminalSize;

struct MosaicProcessTransport {
    std::shared_ptr<ProcessTransport> value;
};

namespace {

MosaicProcessIOStatusC toCStatus(ProcessIOStatus status) {
    switch (status) {
        case ProcessIOStatus::Accepted: return MOSAIC_PROCESS_IO_ACCEPTED;
        case ProcessIOStatus::WouldBlock: return MOSAIC_PROCESS_IO_WOULD_BLOCK;
        case ProcessIOStatus::Closed: return MOSAIC_PROCESS_IO_CLOSED;
        case ProcessIOStatus::Invalid: return MOSAIC_PROCESS_IO_INVALID;
    }
    return MOSAIC_PROCESS_IO_INVALID;
}

bool toCppStream(MosaicProcessStreamC stream, ProcessStream& out) {
    switch (stream) {
        case MOSAIC_PROCESS_STDOUT: out = ProcessStream::Stdout; return true;
        case MOSAIC_PROCESS_STDERR: out = ProcessStream::Stderr; return true;
    }
    return false;
}

MosaicProcessStreamC toCStream(ProcessStream stream) {
    return stream == ProcessStream::Stderr ? MOSAIC_PROCESS_STDERR : MOSAIC_PROCESS_STDOUT;
}

bool toCppSignal(MosaicProcessSignalC signal, ProcessSignal& out) {
    switch (signal) {
        case MOSAIC_PROCESS_SIGNAL_INTERRUPT: out = ProcessSignal::Interrupt; return true;
        case MOSAIC_PROCESS_SIGNAL_TERMINATE: out = ProcessSignal::Terminate; return true;
        case MOSAIC_PROCESS_SIGNAL_QUIT: out = ProcessSignal::Quit; return true;
        case MOSAIC_PROCESS_SIGNAL_HANGUP: out = ProcessSignal::Hangup; return true;
    }
    return false;
}

MosaicProcessSignalC toCSignal(ProcessSignal signal) {
    switch (signal) {
        case ProcessSignal::Interrupt: return MOSAIC_PROCESS_SIGNAL_INTERRUPT;
        case ProcessSignal::Terminate: return MOSAIC_PROCESS_SIGNAL_TERMINATE;
        case ProcessSignal::Quit: return MOSAIC_PROCESS_SIGNAL_QUIT;
        case ProcessSignal::Hangup: return MOSAIC_PROCESS_SIGNAL_HANGUP;
    }
    return MOSAIC_PROCESS_SIGNAL_TERMINATE;
}

TerminalSize toCppTerminalSize(MosaicTerminalSizeC size) {
    return TerminalSize{size.columns, size.rows, size.pixel_width, size.pixel_height};
}

MosaicTerminalSizeC toCTerminalSize(TerminalSize size) {
    return MosaicTerminalSizeC{size.columns, size.rows, size.pixelWidth, size.pixelHeight};
}

std::shared_ptr<ProcessTransport> transportValue(const MosaicProcessTransport* transport) {
    return transport != nullptr ? transport->value : nullptr;
}

std::string_view byteView(const void* bytes, size_t length) {
    return length == 0
        ? std::string_view{}
        : std::string_view(static_cast<const char*>(bytes), length);
}

}  // namespace

extern "C" MosaicProcessTransport* mosaic_process_transport_create(
    const MosaicProcessTransportLimitsC* limits) {
    ProcessTransportLimits configured;
    if (limits != nullptr) {
        configured.maxStdinBytes = limits->max_stdin_bytes;
        configured.maxOutputBytes = limits->max_output_bytes;
        configured.maxSignals = limits->max_signals;
    }
    try {
        auto* handle = new MosaicProcessTransport;
        handle->value = std::make_shared<ProcessTransport>(configured);
        return handle;
    } catch (...) {
        return nullptr;
    }
}

extern "C" void mosaic_process_transport_destroy(MosaicProcessTransport* transport) {
    delete transport;
}

extern "C" MosaicProcessIOStatusC mosaic_process_transport_write_stdin(
    MosaicProcessTransport* transport, const void* bytes, size_t length) {
    const auto value = transportValue(transport);
    if (value == nullptr || (length != 0 && bytes == nullptr)) return MOSAIC_PROCESS_IO_INVALID;
    return toCStatus(value->writeStdin(byteView(bytes, length)));
}

extern "C" size_t mosaic_process_transport_take_stdin(
    MosaicProcessTransport* transport, void* buffer, size_t capacity) {
    const auto value = transportValue(transport);
    if (value == nullptr || capacity == 0 || buffer == nullptr) return 0;
    const std::string data = value->takeStdin(capacity);
    if (!data.empty()) std::memcpy(buffer, data.data(), data.size());
    return data.size();
}

extern "C" void mosaic_process_transport_close_stdin(MosaicProcessTransport* transport) {
    const auto value = transportValue(transport);
    if (value != nullptr) value->closeStdin();
}

extern "C" int mosaic_process_transport_stdin_closed(const MosaicProcessTransport* transport) {
    const auto value = transportValue(transport);
    return value != nullptr && value->stdinClosed() ? 1 : 0;
}

extern "C" size_t mosaic_process_transport_pending_stdin(
    const MosaicProcessTransport* transport) {
    const auto value = transportValue(transport);
    return value != nullptr ? value->pendingStdinBytes() : 0;
}

extern "C" MosaicProcessIOStatusC mosaic_process_transport_write_output(
    MosaicProcessTransport* transport,
    MosaicProcessStreamC stream,
    const void* bytes,
    size_t length) {
    const auto value = transportValue(transport);
    ProcessStream converted;
    if (value == nullptr || !toCppStream(stream, converted) ||
        (length != 0 && bytes == nullptr)) {
        return MOSAIC_PROCESS_IO_INVALID;
    }
    return toCStatus(value->writeOutput(converted, byteView(bytes, length)));
}

extern "C" MosaicProcessReadResultC mosaic_process_transport_read_output(
    MosaicProcessTransport* transport, void* buffer, size_t capacity) {
    MosaicProcessReadResultC result{
        MOSAIC_PROCESS_IO_INVALID,
        MOSAIC_PROCESS_STDOUT,
        0,
    };
    const auto value = transportValue(transport);
    if (value == nullptr || capacity == 0 || buffer == nullptr) return result;
    const auto chunk = value->takeOutputChunk(capacity);
    if (!chunk.has_value()) {
        result.status = value->completed()
            ? MOSAIC_PROCESS_IO_CLOSED
            : MOSAIC_PROCESS_IO_WOULD_BLOCK;
        return result;
    }
    if (!chunk->data.empty()) std::memcpy(buffer, chunk->data.data(), chunk->data.size());
    result.status = MOSAIC_PROCESS_IO_ACCEPTED;
    result.stream = toCStream(chunk->stream);
    result.bytes_read = chunk->data.size();
    return result;
}

extern "C" size_t mosaic_process_transport_pending_output(
    const MosaicProcessTransport* transport) {
    const auto value = transportValue(transport);
    return value != nullptr ? value->pendingOutputBytes() : 0;
}

extern "C" MosaicProcessIOStatusC mosaic_process_transport_send_signal(
    MosaicProcessTransport* transport, MosaicProcessSignalC signal) {
    const auto value = transportValue(transport);
    ProcessSignal converted;
    if (value == nullptr || !toCppSignal(signal, converted)) return MOSAIC_PROCESS_IO_INVALID;
    return toCStatus(value->sendSignal(converted));
}

extern "C" size_t mosaic_process_transport_take_signals(
    MosaicProcessTransport* transport,
    MosaicProcessSignalC* signals,
    size_t capacity) {
    const auto value = transportValue(transport);
    if (value == nullptr || capacity == 0 || signals == nullptr) return 0;
    const auto drained = value->takeSignals(capacity);
    for (size_t index = 0; index < drained.size(); ++index) {
        signals[index] = toCSignal(drained[index]);
    }
    return drained.size();
}

extern "C" size_t mosaic_process_transport_pending_signals(
    const MosaicProcessTransport* transport) {
    const auto value = transportValue(transport);
    return value != nullptr ? value->pendingSignals() : 0;
}

extern "C" MosaicProcessIOStatusC mosaic_process_transport_resize(
    MosaicProcessTransport* transport, MosaicTerminalSizeC size) {
    const auto value = transportValue(transport);
    if (value == nullptr) return MOSAIC_PROCESS_IO_INVALID;
    return toCStatus(value->resize(toCppTerminalSize(size)));
}

extern "C" MosaicTerminalSizeC mosaic_process_transport_terminal_size(
    const MosaicProcessTransport* transport) {
    const auto value = transportValue(transport);
    return value != nullptr ? toCTerminalSize(value->terminalSize())
                            : MosaicTerminalSizeC{0, 0, 0, 0};
}

extern "C" uint64_t mosaic_process_transport_resize_generation(
    const MosaicProcessTransport* transport) {
    const auto value = transportValue(transport);
    return value != nullptr ? value->resizeGeneration() : 0;
}

extern "C" int mosaic_process_transport_complete(
    MosaicProcessTransport* transport, int exit_code) {
    const auto value = transportValue(transport);
    return value != nullptr && value->complete(exit_code) ? 1 : 0;
}

extern "C" int mosaic_process_transport_completed(const MosaicProcessTransport* transport) {
    const auto value = transportValue(transport);
    return value != nullptr && value->completed() ? 1 : 0;
}

extern "C" int mosaic_process_transport_exit_code(
    const MosaicProcessTransport* transport, int* exit_code) {
    const auto value = transportValue(transport);
    if (value == nullptr || exit_code == nullptr) return 0;
    const auto code = value->exitCode();
    if (!code.has_value()) return 0;
    *exit_code = *code;
    return 1;
}
