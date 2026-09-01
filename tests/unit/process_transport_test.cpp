/*
 * Mosaic — interactive process transport tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Backpressure, ordering, EOF, signal, resize, completion and C ABI.
 * Changelog:
 * - 2026-08-29: cover the C/Swift transport bridge.
 * - 2026-08-29: initial transport contract suite.
 */
#include <mosaic/process/ProcessTransport.h>
#include <mosaic/process/ProcessTransportC.h>

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

using mosaic::process::ProcessIOStatus;
using mosaic::process::ProcessSignal;
using mosaic::process::ProcessStream;
using mosaic::process::ProcessTransport;
using mosaic::process::ProcessTransportLimits;
using mosaic::process::TerminalSize;

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "process-transport test failed: " << message << '\n';
        std::abort();
    }
}

}  // namespace

int main() {
    ProcessTransportLimits limits;
    limits.maxStdinBytes = 8;
    limits.maxOutputBytes = 10;
    limits.maxSignals = 2;
    ProcessTransport transport(limits);

    require(transport.writeStdin("abcd") == ProcessIOStatus::Accepted, "accept stdin");
    require(transport.writeStdin("efgh") == ProcessIOStatus::Accepted, "fill stdin buffer");
    require(transport.writeStdin("i") == ProcessIOStatus::WouldBlock, "stdin backpressure");
    require(transport.pendingStdinBytes() == 8, "stdin pending bytes");
    require(transport.takeStdin(3) == "abc", "partial stdin drain");
    require(transport.writeStdin("ijk") == ProcessIOStatus::Accepted,
            "stdin capacity is reusable after partial drain");
    require(transport.takeStdin(32) == "defghijk", "stdin preserves byte order");

    transport.closeStdin();
    transport.closeStdin();
    require(transport.stdinClosed(), "stdin EOF is idempotent");
    require(transport.writeStdin("x") == ProcessIOStatus::Closed, "stdin rejects after EOF");

    require(transport.writeOutput(ProcessStream::Stdout, "out") == ProcessIOStatus::Accepted,
            "stdout accepted");
    require(transport.writeOutput(ProcessStream::Stderr, "ERR") == ProcessIOStatus::Accepted,
            "stderr accepted");
    require(transport.writeOutput(ProcessStream::Stdout, "tail") == ProcessIOStatus::Accepted,
            "interleaved stdout accepted");
    require(transport.pendingOutputBytes() == 10, "output byte accounting");
    require(transport.writeOutput(ProcessStream::Stdout, "x") == ProcessIOStatus::WouldBlock,
            "output backpressure never truncates");

    auto chunks = transport.takeOutput(5);
    require(chunks.size() == 2, "partial drain crosses stream boundary");
    require(chunks[0].stream == ProcessStream::Stdout && chunks[0].data == "out",
            "stdout ordering");
    require(chunks[1].stream == ProcessStream::Stderr && chunks[1].data == "ER",
            "stderr chunk splitting");
    require(transport.pendingOutputBytes() == 5, "partial output accounting");

    chunks = transport.takeOutput(16);
    require(chunks.size() == 2, "remaining output retains stream separation");
    require(chunks[0].stream == ProcessStream::Stderr && chunks[0].data == "R",
            "split stderr remainder");
    require(chunks[1].stream == ProcessStream::Stdout && chunks[1].data == "tail",
            "stdout follows stderr remainder");
    require(transport.pendingOutputBytes() == 0, "output fully drained");

    require(transport.sendSignal(ProcessSignal::Interrupt) == ProcessIOStatus::Accepted,
            "queue interrupt");
    require(transport.sendSignal(ProcessSignal::Terminate) == ProcessIOStatus::Accepted,
            "queue terminate");
    require(transport.sendSignal(ProcessSignal::Quit) == ProcessIOStatus::WouldBlock,
            "signal queue backpressure");
    auto signals = transport.takeSignals(1);
    require(signals.size() == 1 && signals[0] == ProcessSignal::Interrupt,
            "signal ordering and bounded drain");
    require(transport.sendSignal(ProcessSignal::Quit) == ProcessIOStatus::Accepted,
            "signal capacity reusable");
    signals = transport.takeSignals();
    require(signals.size() == 2 && signals[0] == ProcessSignal::Terminate &&
                signals[1] == ProcessSignal::Quit,
            "remaining signal ordering");

    require(transport.terminalSize() == TerminalSize{}, "default terminal dimensions");
    require(transport.resize(TerminalSize{120, 40, 1440, 900}) == ProcessIOStatus::Accepted,
            "terminal resize accepted");
    require(transport.resizeGeneration() == 1, "resize generation increments");
    require(transport.resize(TerminalSize{120, 40, 1440, 900}) == ProcessIOStatus::Accepted,
            "identical resize accepted");
    require(transport.resizeGeneration() == 1, "identical resize is coalesced");
    require(transport.resize(TerminalSize{0, 40, 0, 0}) == ProcessIOStatus::Invalid,
            "zero-column resize rejected");

    require(transport.writeOutput(ProcessStream::Stdout, "done") == ProcessIOStatus::Accepted,
            "final output before completion");
    require(transport.complete(17), "first completion wins");
    require(!transport.complete(0), "completion is immutable");
    require(transport.completed() && transport.exitCode().has_value() &&
                *transport.exitCode() == 17,
            "exit status retained");
    require(transport.stdinClosed(), "completion closes stdin");
    require(transport.writeOutput(ProcessStream::Stdout, "late") == ProcessIOStatus::Closed,
            "late output rejected");
    require(transport.sendSignal(ProcessSignal::Hangup) == ProcessIOStatus::Closed,
            "late signal rejected");
    require(transport.resize(TerminalSize{80, 24, 0, 0}) == ProcessIOStatus::Closed,
            "late resize rejected");

    chunks = transport.takeOutput(16);
    require(chunks.size() == 1 && chunks[0].data == "done",
            "queued output remains drainable after completion");

    MosaicProcessTransportLimitsC cLimits{8, 10, 2};
    MosaicProcessTransport* cTransport = mosaic_process_transport_create(&cLimits);
    require(cTransport != nullptr, "C ABI creates transport");
    require(mosaic_process_transport_write_stdin(cTransport, nullptr, 0) ==
                MOSAIC_PROCESS_IO_ACCEPTED,
            "C ABI accepts empty NULL stdin write");
    require(mosaic_process_transport_write_stdin(cTransport, "input", 5) ==
                MOSAIC_PROCESS_IO_ACCEPTED,
            "C ABI writes stdin");
    char buffer[16]{};
    require(mosaic_process_transport_take_stdin(cTransport, buffer, 3) == 3 &&
                std::string(buffer, 3) == "inp",
            "C ABI runtime drains stdin");
    require(mosaic_process_transport_pending_stdin(cTransport) == 2,
            "C ABI stdin accounting");

    require(mosaic_process_transport_write_output(
                cTransport, MOSAIC_PROCESS_STDOUT, "abc", 3) == MOSAIC_PROCESS_IO_ACCEPTED,
            "C ABI writes stdout");
    require(mosaic_process_transport_write_output(
                cTransport, MOSAIC_PROCESS_STDERR, "ERR", 3) == MOSAIC_PROCESS_IO_ACCEPTED,
            "C ABI writes stderr");
    std::memset(buffer, 0, sizeof(buffer));
    MosaicProcessReadResultC readResult =
        mosaic_process_transport_read_output(cTransport, buffer, 2);
    require(readResult.status == MOSAIC_PROCESS_IO_ACCEPTED &&
                readResult.stream == MOSAIC_PROCESS_STDOUT && readResult.bytes_read == 2 &&
                std::string(buffer, 2) == "ab",
            "C ABI partial output read preserves stdout tag");
    std::memset(buffer, 0, sizeof(buffer));
    readResult = mosaic_process_transport_read_output(cTransport, buffer, sizeof(buffer));
    require(readResult.status == MOSAIC_PROCESS_IO_ACCEPTED &&
                readResult.stream == MOSAIC_PROCESS_STDOUT && readResult.bytes_read == 1 &&
                buffer[0] == 'c',
            "C ABI drains remainder without crossing stream boundary");
    std::memset(buffer, 0, sizeof(buffer));
    readResult = mosaic_process_transport_read_output(cTransport, buffer, sizeof(buffer));
    require(readResult.status == MOSAIC_PROCESS_IO_ACCEPTED &&
                readResult.stream == MOSAIC_PROCESS_STDERR && readResult.bytes_read == 3 &&
                std::string(buffer, 3) == "ERR",
            "C ABI keeps stderr separate");
    readResult = mosaic_process_transport_read_output(cTransport, buffer, sizeof(buffer));
    require(readResult.status == MOSAIC_PROCESS_IO_WOULD_BLOCK,
            "C ABI reports empty live output as would-block");

    require(mosaic_process_transport_send_signal(
                cTransport, MOSAIC_PROCESS_SIGNAL_INTERRUPT) == MOSAIC_PROCESS_IO_ACCEPTED,
            "C ABI queues signal");
    MosaicProcessSignalC cSignals[2]{};
    require(mosaic_process_transport_take_signals(cTransport, cSignals, 2) == 1 &&
                cSignals[0] == MOSAIC_PROCESS_SIGNAL_INTERRUPT,
            "C ABI drains signal");
    require(mosaic_process_transport_resize(
                cTransport, MosaicTerminalSizeC{100, 30, 1000, 600}) ==
                MOSAIC_PROCESS_IO_ACCEPTED,
            "C ABI resizes terminal");
    const MosaicTerminalSizeC cSize = mosaic_process_transport_terminal_size(cTransport);
    require(cSize.columns == 100 && cSize.rows == 30 &&
                mosaic_process_transport_resize_generation(cTransport) == 1,
            "C ABI exposes terminal state");

    int cExitCode = -1;
    require(mosaic_process_transport_exit_code(cTransport, &cExitCode) == 0,
            "C ABI hides exit code before completion");
    require(mosaic_process_transport_complete(cTransport, 23) == 1 &&
                mosaic_process_transport_completed(cTransport) == 1,
            "C ABI completes transport");
    require(mosaic_process_transport_exit_code(cTransport, &cExitCode) == 1 && cExitCode == 23,
            "C ABI returns exit code");
    readResult = mosaic_process_transport_read_output(cTransport, buffer, sizeof(buffer));
    require(readResult.status == MOSAIC_PROCESS_IO_CLOSED,
            "C ABI reports drained completed output as closed");
    require(mosaic_process_transport_write_stdin(cTransport, "late", 4) ==
                MOSAIC_PROCESS_IO_CLOSED,
            "C ABI rejects stdin after completion");
    mosaic_process_transport_destroy(cTransport);

    require(mosaic_process_transport_write_stdin(nullptr, "x", 1) ==
                MOSAIC_PROCESS_IO_INVALID,
            "C ABI rejects null handles");

    std::cout << "interactive process transport tests passed\n";
    return 0;
}
