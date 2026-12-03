/*
 * Mosaic — runtime interactive I/O shared ring ABI.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Cross-process SPSC byte stdin plus EOF/signal/resize control shared
 *         by the mobile host and an isolated runtime guest generation.
 * Changelog: 2026-08-29 — ABI v1.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <mosaic/core/AtomicCompat.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MOSAIC_RUNTIME_IO_RING_MAGIC 0x4D525431u /* MRT1 */
#define MOSAIC_RUNTIME_IO_RING_VERSION 1u
#define MOSAIC_RUNTIME_IO_BYTE_CAPACITY (256u * 1024u)
#define MOSAIC_RUNTIME_IO_SIGNAL_CAPACITY 64u

typedef enum MosaicRuntimeIOSignal {
    MOSAIC_RUNTIME_IO_SIGNAL_INTERRUPT = 1,
    MOSAIC_RUNTIME_IO_SIGNAL_TERMINATE = 2,
    MOSAIC_RUNTIME_IO_SIGNAL_QUIT = 3,
    MOSAIC_RUNTIME_IO_SIGNAL_HANGUP = 4,
} MosaicRuntimeIOSignal;

typedef struct MosaicRuntimeIORing {
    uint32_t magic;
    uint32_t version;
    uint32_t byte_capacity;
    uint32_t signal_capacity;

    /* Host producer / guest consumer stdin lane. */
    uint64_t stdin_write_index;
    uint8_t stdin_producer_padding[56];
    uint64_t stdin_read_index;
    uint8_t stdin_closed;
    uint8_t stdin_consumer_padding[47];

    /* Host producer / guest consumer signal lane. */
    uint64_t signal_write_index;
    uint8_t signal_producer_padding[56];
    uint64_t signal_read_index;
    uint8_t signal_consumer_padding[56];

    /* Latest-value terminal geometry; resize_generation publishes changes. */
    uint16_t columns;
    uint16_t rows;
    uint16_t pixel_width;
    uint16_t pixel_height;
    uint64_t resize_generation;

    uint8_t signals[MOSAIC_RUNTIME_IO_SIGNAL_CAPACITY];
    uint8_t stdin_bytes[MOSAIC_RUNTIME_IO_BYTE_CAPACITY];
} MosaicRuntimeIORing;

static inline size_t mosaic_runtime_io_ring_bytes(void) {
    return sizeof(MosaicRuntimeIORing);
}

static inline int mosaic_runtime_io_ring_is_valid(const MosaicRuntimeIORing* ring) {
    if (ring == NULL) return 0;
    const uint32_t magic = MOSAIC_ATOMIC_LOAD(&ring->magic, MOSAIC_ORDER_ACQUIRE);
    return magic == MOSAIC_RUNTIME_IO_RING_MAGIC &&
           ring->version == MOSAIC_RUNTIME_IO_RING_VERSION &&
           ring->byte_capacity == MOSAIC_RUNTIME_IO_BYTE_CAPACITY &&
           ring->signal_capacity == MOSAIC_RUNTIME_IO_SIGNAL_CAPACITY;
}

static inline void mosaic_runtime_io_ring_initialize(MosaicRuntimeIORing* ring,
                                                      uint16_t columns,
                                                      uint16_t rows) {
    if (ring == NULL) return;
    memset(ring, 0, sizeof(*ring));
    ring->version = MOSAIC_RUNTIME_IO_RING_VERSION;
    ring->byte_capacity = MOSAIC_RUNTIME_IO_BYTE_CAPACITY;
    ring->signal_capacity = MOSAIC_RUNTIME_IO_SIGNAL_CAPACITY;
    ring->columns = columns != 0 ? columns : 80;
    ring->rows = rows != 0 ? rows : 24;
    MOSAIC_ATOMIC_STORE(&ring->magic, MOSAIC_RUNTIME_IO_RING_MAGIC, MOSAIC_ORDER_RELEASE);
}

static inline size_t mosaic_runtime_io_write_stdin(MosaicRuntimeIORing* ring,
                                                   const void* bytes,
                                                   size_t length) {
    if (!mosaic_runtime_io_ring_is_valid(ring) || (length != 0 && bytes == NULL) ||
        MOSAIC_ATOMIC_LOAD(&ring->stdin_closed, MOSAIC_ORDER_ACQUIRE) != 0) return 0;
    const uint64_t write_index = MOSAIC_ATOMIC_LOAD(&ring->stdin_write_index, MOSAIC_ORDER_RELAXED);
    const uint64_t read_index = MOSAIC_ATOMIC_LOAD(&ring->stdin_read_index, MOSAIC_ORDER_ACQUIRE);
    const uint64_t occupied = write_index - read_index;
    if (occupied >= MOSAIC_RUNTIME_IO_BYTE_CAPACITY) return 0;
    const size_t available = (size_t)(MOSAIC_RUNTIME_IO_BYTE_CAPACITY - occupied);
    const size_t count = length < available ? length : available;
    const uint8_t* source = (const uint8_t*)bytes;
    for (size_t index = 0; index < count; ++index) {
        ring->stdin_bytes[(write_index + index) % MOSAIC_RUNTIME_IO_BYTE_CAPACITY] = source[index];
    }
    MOSAIC_ATOMIC_STORE(&ring->stdin_write_index, write_index + count, MOSAIC_ORDER_RELEASE);
    return count;
}

static inline size_t mosaic_runtime_io_read_stdin(MosaicRuntimeIORing* ring,
                                                  void* bytes,
                                                  size_t capacity) {
    if (!mosaic_runtime_io_ring_is_valid(ring) || bytes == NULL || capacity == 0) return 0;
    const uint64_t read_index = MOSAIC_ATOMIC_LOAD(&ring->stdin_read_index, MOSAIC_ORDER_RELAXED);
    const uint64_t write_index = MOSAIC_ATOMIC_LOAD(&ring->stdin_write_index, MOSAIC_ORDER_ACQUIRE);
    const uint64_t available = write_index - read_index;
    const size_t count = capacity < available ? capacity : (size_t)available;
    uint8_t* destination = (uint8_t*)bytes;
    for (size_t index = 0; index < count; ++index) {
        destination[index] = ring->stdin_bytes[(read_index + index) % MOSAIC_RUNTIME_IO_BYTE_CAPACITY];
    }
    MOSAIC_ATOMIC_STORE(&ring->stdin_read_index, read_index + count, MOSAIC_ORDER_RELEASE);
    return count;
}

static inline void mosaic_runtime_io_close_stdin(MosaicRuntimeIORing* ring) {
    if (!mosaic_runtime_io_ring_is_valid(ring)) return;
    MOSAIC_ATOMIC_STORE(&ring->stdin_closed, 1u, MOSAIC_ORDER_RELEASE);
}

static inline int mosaic_runtime_io_stdin_closed(const MosaicRuntimeIORing* ring) {
    if (!mosaic_runtime_io_ring_is_valid(ring)) return 1;
    return MOSAIC_ATOMIC_LOAD(&ring->stdin_closed, MOSAIC_ORDER_ACQUIRE) != 0;
}

static inline size_t mosaic_runtime_io_pending_stdin(const MosaicRuntimeIORing* ring) {
    if (!mosaic_runtime_io_ring_is_valid(ring)) return 0;
    const uint64_t write_index = MOSAIC_ATOMIC_LOAD(&ring->stdin_write_index, MOSAIC_ORDER_ACQUIRE);
    const uint64_t read_index = MOSAIC_ATOMIC_LOAD(&ring->stdin_read_index, MOSAIC_ORDER_ACQUIRE);
    return (size_t)(write_index - read_index);
}

static inline int mosaic_runtime_io_send_signal(MosaicRuntimeIORing* ring,
                                                MosaicRuntimeIOSignal signal) {
    if (!mosaic_runtime_io_ring_is_valid(ring) || signal < MOSAIC_RUNTIME_IO_SIGNAL_INTERRUPT ||
        signal > MOSAIC_RUNTIME_IO_SIGNAL_HANGUP) return 0;
    const uint64_t write_index = MOSAIC_ATOMIC_LOAD(&ring->signal_write_index, MOSAIC_ORDER_RELAXED);
    const uint64_t read_index = MOSAIC_ATOMIC_LOAD(&ring->signal_read_index, MOSAIC_ORDER_ACQUIRE);
    if (write_index - read_index >= MOSAIC_RUNTIME_IO_SIGNAL_CAPACITY) return 0;
    ring->signals[write_index % MOSAIC_RUNTIME_IO_SIGNAL_CAPACITY] = (uint8_t)signal;
    MOSAIC_ATOMIC_STORE(&ring->signal_write_index, write_index + 1u, MOSAIC_ORDER_RELEASE);
    return 1;
}

static inline int mosaic_runtime_io_take_signal(MosaicRuntimeIORing* ring,
                                                MosaicRuntimeIOSignal* signal) {
    if (!mosaic_runtime_io_ring_is_valid(ring) || signal == NULL) return 0;
    const uint64_t read_index = MOSAIC_ATOMIC_LOAD(&ring->signal_read_index, MOSAIC_ORDER_RELAXED);
    const uint64_t write_index = MOSAIC_ATOMIC_LOAD(&ring->signal_write_index, MOSAIC_ORDER_ACQUIRE);
    if (read_index == write_index) return 0;
    *signal = (MosaicRuntimeIOSignal)ring->signals[read_index % MOSAIC_RUNTIME_IO_SIGNAL_CAPACITY];
    MOSAIC_ATOMIC_STORE(&ring->signal_read_index, read_index + 1u, MOSAIC_ORDER_RELEASE);
    return 1;
}

static inline int mosaic_runtime_io_resize(MosaicRuntimeIORing* ring,
                                           uint16_t columns,
                                           uint16_t rows,
                                           uint16_t pixel_width,
                                           uint16_t pixel_height) {
    if (!mosaic_runtime_io_ring_is_valid(ring) || columns == 0 || rows == 0) return 0;
    ring->columns = columns;
    ring->rows = rows;
    ring->pixel_width = pixel_width;
    ring->pixel_height = pixel_height;
    const uint64_t generation = MOSAIC_ATOMIC_LOAD(&ring->resize_generation, MOSAIC_ORDER_RELAXED);
    MOSAIC_ATOMIC_STORE(&ring->resize_generation, generation + 1u, MOSAIC_ORDER_RELEASE);
    return 1;
}

static inline uint64_t mosaic_runtime_io_terminal_size(const MosaicRuntimeIORing* ring,
                                                       uint16_t* columns,
                                                       uint16_t* rows,
                                                       uint16_t* pixel_width,
                                                       uint16_t* pixel_height) {
    if (!mosaic_runtime_io_ring_is_valid(ring)) return 0;
    const uint64_t generation = MOSAIC_ATOMIC_LOAD(&ring->resize_generation, MOSAIC_ORDER_ACQUIRE);
    if (columns != NULL) *columns = ring->columns;
    if (rows != NULL) *rows = ring->rows;
    if (pixel_width != NULL) *pixel_width = ring->pixel_width;
    if (pixel_height != NULL) *pixel_height = ring->pixel_height;
    return generation;
}

#ifdef __cplusplus
}  // extern "C"
#endif
