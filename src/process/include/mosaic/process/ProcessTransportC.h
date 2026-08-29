/*
 * Mosaic — interactive process transport C ABI.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Opaque C bridge for Swift/Objective-C and embedded language runtimes.
 * Changelog:
 * - 2026-08-29: initial transport C ABI.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MosaicProcessTransport MosaicProcessTransport;

typedef enum MosaicProcessStreamC {
    MOSAIC_PROCESS_STDOUT = 0,
    MOSAIC_PROCESS_STDERR = 1,
} MosaicProcessStreamC;

typedef enum MosaicProcessSignalC {
    MOSAIC_PROCESS_SIGNAL_INTERRUPT = 0,
    MOSAIC_PROCESS_SIGNAL_TERMINATE = 1,
    MOSAIC_PROCESS_SIGNAL_QUIT = 2,
    MOSAIC_PROCESS_SIGNAL_HANGUP = 3,
} MosaicProcessSignalC;

typedef enum MosaicProcessIOStatusC {
    MOSAIC_PROCESS_IO_ACCEPTED = 0,
    MOSAIC_PROCESS_IO_WOULD_BLOCK = 1,
    MOSAIC_PROCESS_IO_CLOSED = 2,
    MOSAIC_PROCESS_IO_INVALID = 3,
} MosaicProcessIOStatusC;

typedef struct MosaicProcessTransportLimitsC {
    size_t max_stdin_bytes;
    size_t max_output_bytes;
    size_t max_signals;
} MosaicProcessTransportLimitsC;

typedef struct MosaicTerminalSizeC {
    uint16_t columns;
    uint16_t rows;
    uint16_t pixel_width;
    uint16_t pixel_height;
} MosaicTerminalSizeC;

typedef struct MosaicProcessReadResultC {
    MosaicProcessIOStatusC status;
    MosaicProcessStreamC stream;
    size_t bytes_read;
} MosaicProcessReadResultC;

/// Creates a transport. Pass NULL for production defaults. Zero values in a
/// supplied limits structure are clamped to one byte/signal by the C++ core.
MosaicProcessTransport* mosaic_process_transport_create(
    const MosaicProcessTransportLimitsC* limits);
void mosaic_process_transport_destroy(MosaicProcessTransport* transport);

MosaicProcessIOStatusC mosaic_process_transport_write_stdin(
    MosaicProcessTransport* transport, const void* bytes, size_t length);
size_t mosaic_process_transport_take_stdin(
    MosaicProcessTransport* transport, void* buffer, size_t capacity);
void mosaic_process_transport_close_stdin(MosaicProcessTransport* transport);
int mosaic_process_transport_stdin_closed(const MosaicProcessTransport* transport);
size_t mosaic_process_transport_pending_stdin(const MosaicProcessTransport* transport);

MosaicProcessIOStatusC mosaic_process_transport_write_output(
    MosaicProcessTransport* transport,
    MosaicProcessStreamC stream,
    const void* bytes,
    size_t length);
MosaicProcessReadResultC mosaic_process_transport_read_output(
    MosaicProcessTransport* transport, void* buffer, size_t capacity);
size_t mosaic_process_transport_pending_output(const MosaicProcessTransport* transport);

MosaicProcessIOStatusC mosaic_process_transport_send_signal(
    MosaicProcessTransport* transport, MosaicProcessSignalC signal);
size_t mosaic_process_transport_take_signals(
    MosaicProcessTransport* transport,
    MosaicProcessSignalC* signals,
    size_t capacity);
size_t mosaic_process_transport_pending_signals(const MosaicProcessTransport* transport);

MosaicProcessIOStatusC mosaic_process_transport_resize(
    MosaicProcessTransport* transport, MosaicTerminalSizeC size);
MosaicTerminalSizeC mosaic_process_transport_terminal_size(
    const MosaicProcessTransport* transport);
uint64_t mosaic_process_transport_resize_generation(
    const MosaicProcessTransport* transport);

int mosaic_process_transport_complete(MosaicProcessTransport* transport, int exit_code);
int mosaic_process_transport_completed(const MosaicProcessTransport* transport);
/// Returns 1 and writes `exit_code` after completion, otherwise returns 0.
int mosaic_process_transport_exit_code(
    const MosaicProcessTransport* transport, int* exit_code);

#ifdef __cplusplus
}
#endif
