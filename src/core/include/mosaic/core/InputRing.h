/*
 * Mosaic — low-latency guest input ring ABI.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: dependency-neutral, cross-process SPSC ring used by the mobile host
 * and guest compatibility layer for high-frequency pointer/keyboard input.
 * Changelog:
 * - 2026-08-31: use one reserved record byte for frontend-resolved click count.
 * - 2026-08-29: coalesce each idle period to a single cross-process doorbell.
 * - 2026-08-29: keep edge wakeups armed until the consumer actually runs.
 * - 2026-08-29: bump ABI to v3 for race-free edge-triggered consumer wakeups.
 * - 2026-08-29: bump ABI to v2 for ordered text-sidecar semantics.
 * - 2026-08-29: define ordered text-sidecar metadata without changing record size.
 * - 2026-08-29: publish ring validity with an acquire/release magic commit marker.
 * - 2026-08-29: initial bounded binary input transport contract.
 */
#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MOSAIC_INPUT_RING_MAGIC 0x4D495231u /* MIR1 */
#define MOSAIC_INPUT_RING_VERSION 3u
#define MOSAIC_INPUT_RING_CAPACITY 4096u
#define MOSAIC_INPUT_RING_CRITICAL_RESERVE 128u
#define MOSAIC_INPUT_RING_CHARACTER_BYTES 96u

#define MOSAIC_INPUT_RING_FLAG_TEXT_SIDECAR 0x01u

#define MOSAIC_INPUT_RING_WAKE_ACTIVE 0u
#define MOSAIC_INPUT_RING_WAKE_ARMED 1u
#define MOSAIC_INPUT_RING_WAKE_POSTED 2u

typedef enum MosaicInputRingKind {
    MOSAIC_INPUT_RING_KIND_INVALID = 0,
    MOSAIC_INPUT_RING_KIND_MOUSE_MOVE = 1,
    MOSAIC_INPUT_RING_KIND_MOUSE_DOWN = 2,
    MOSAIC_INPUT_RING_KIND_MOUSE_UP = 3,
    MOSAIC_INPUT_RING_KIND_SCROLL = 4,
    MOSAIC_INPUT_RING_KIND_KEY_DOWN = 5,
    MOSAIC_INPUT_RING_KIND_KEY_UP = 6,
    MOSAIC_INPUT_RING_KIND_FLAGS_CHANGED = 7,
} MosaicInputRingKind;

typedef struct MosaicInputRingRecord {
    uint64_t sequence;
    uint32_t kind;
    int32_t button;
    uint32_t buttons;
    uint32_t modifiers;
    uint32_t key_code;
    uint32_t character_length;
    uint8_t is_repeat;
    uint8_t flags;
    /* Occupies the first previously-reserved byte, preserving every existing
     * field offset and the 168-byte record size. Zero means legacy/unspecified. */
    uint8_t click_count;
    uint8_t reserved0[5];
    double x;
    double y;
    double delta_x;
    double delta_y;
    char characters[MOSAIC_INPUT_RING_CHARACTER_BYTES];
} MosaicInputRingRecord;

typedef struct MosaicInputRing {
    uint32_t magic;
    uint32_t version;
    uint32_t capacity;
    uint32_t record_size;
    uint64_t write_index;
    uint64_t dropped_records;
    uint8_t producer_padding[32];
    uint64_t read_index;
    uint32_t consumer_ready;
    uint32_t consumer_waiting;
    uint8_t consumer_padding[48];
    MosaicInputRingRecord records[MOSAIC_INPUT_RING_CAPACITY];
} MosaicInputRing;

#if defined(__cplusplus)
static_assert(sizeof(MosaicInputRingRecord) == 168,
              "MosaicInputRingRecord ABI must remain fixed");
#else
_Static_assert(sizeof(MosaicInputRingRecord) == 168,
               "MosaicInputRingRecord ABI must remain fixed");
#endif

static inline size_t mosaic_input_ring_bytes(void) { return sizeof(MosaicInputRing); }

static inline int mosaic_input_ring_is_valid(const MosaicInputRing* ring) {
    if (ring == NULL) return 0;
    const uint32_t magic = __atomic_load_n(&ring->magic, __ATOMIC_ACQUIRE);
    return magic == MOSAIC_INPUT_RING_MAGIC &&
           ring->version == MOSAIC_INPUT_RING_VERSION &&
           ring->capacity == MOSAIC_INPUT_RING_CAPACITY &&
           ring->record_size == sizeof(MosaicInputRingRecord);
}

static inline void mosaic_input_ring_initialize(MosaicInputRing* ring) {
    if (ring == NULL) return;
    memset(ring, 0, sizeof(*ring));
    ring->version = MOSAIC_INPUT_RING_VERSION;
    ring->capacity = MOSAIC_INPUT_RING_CAPACITY;
    ring->record_size = (uint32_t)sizeof(MosaicInputRingRecord);
    __atomic_store_n(&ring->write_index, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->read_index, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->dropped_records, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->consumer_ready, 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&ring->consumer_waiting, MOSAIC_INPUT_RING_WAKE_ACTIVE,
                     __ATOMIC_RELAXED);
    __atomic_store_n(&ring->magic, MOSAIC_INPUT_RING_MAGIC, __ATOMIC_RELEASE);
}

static inline int mosaic_input_ring_kind_is_coalescible(uint32_t kind) {
    return kind == MOSAIC_INPUT_RING_KIND_MOUSE_MOVE ||
           kind == MOSAIC_INPUT_RING_KIND_SCROLL;
}

static inline int mosaic_input_ring_consumer_is_ready(const MosaicInputRing* ring) {
    if (!mosaic_input_ring_is_valid(ring)) return 0;
    return __atomic_load_n(&ring->consumer_ready, __ATOMIC_ACQUIRE) != 0u;
}

static inline void mosaic_input_ring_set_consumer_ready(MosaicInputRing* ring, int ready) {
    if (!mosaic_input_ring_is_valid(ring)) return;
    if (!ready) {
        __atomic_store_n(&ring->consumer_waiting, MOSAIC_INPUT_RING_WAKE_ACTIVE,
                         __ATOMIC_RELEASE);
    }
    __atomic_store_n(&ring->consumer_ready, ready ? 1u : 0u, __ATOMIC_RELEASE);
}

static inline int mosaic_input_ring_push(MosaicInputRing* ring,
                                         const MosaicInputRingRecord* record) {
    if (!mosaic_input_ring_is_valid(ring) || record == NULL) return 0;
    const uint64_t write_index = __atomic_load_n(&ring->write_index, __ATOMIC_RELAXED);
    const uint64_t read_index = __atomic_load_n(&ring->read_index, __ATOMIC_ACQUIRE);
    const uint64_t occupancy = write_index - read_index;
    const uint64_t soft_limit =
        (uint64_t)MOSAIC_INPUT_RING_CAPACITY - MOSAIC_INPUT_RING_CRITICAL_RESERVE;
    if (occupancy >= MOSAIC_INPUT_RING_CAPACITY ||
        (mosaic_input_ring_kind_is_coalescible(record->kind) && occupancy >= soft_limit)) {
        __atomic_fetch_add(&ring->dropped_records, 1u, __ATOMIC_RELAXED);
        return 0;
    }
    MosaicInputRingRecord published = *record;
    published.sequence = write_index + 1u;
    ring->records[write_index % MOSAIC_INPUT_RING_CAPACITY] = published;
    __atomic_store_n(&ring->write_index, write_index + 1u, __ATOMIC_RELEASE);
    return 1;
}

static inline int mosaic_input_ring_pop(MosaicInputRing* ring,
                                        MosaicInputRingRecord* record) {
    if (!mosaic_input_ring_is_valid(ring) || record == NULL) return 0;
    const uint64_t read_index = __atomic_load_n(&ring->read_index, __ATOMIC_RELAXED);
    const uint64_t write_index = __atomic_load_n(&ring->write_index, __ATOMIC_ACQUIRE);
    if (read_index == write_index) return 0;
    *record = ring->records[read_index % MOSAIC_INPUT_RING_CAPACITY];
    __atomic_store_n(&ring->read_index, read_index + 1u, __ATOMIC_RELEASE);
    return 1;
}

static inline uint64_t mosaic_input_ring_pending(const MosaicInputRing* ring) {
    if (!mosaic_input_ring_is_valid(ring)) return 0u;
    const uint64_t write_index = __atomic_load_n(&ring->write_index, __ATOMIC_ACQUIRE);
    const uint64_t read_index = __atomic_load_n(&ring->read_index, __ATOMIC_ACQUIRE);
    return write_index - read_index;
}

static inline int mosaic_input_ring_prepare_consumer_sleep(MosaicInputRing* ring) {
    if (!mosaic_input_ring_is_valid(ring) ||
        !mosaic_input_ring_consumer_is_ready(ring)) return 0;
    __atomic_store_n(&ring->consumer_waiting, MOSAIC_INPUT_RING_WAKE_ARMED,
                     __ATOMIC_RELEASE);
    if (mosaic_input_ring_pending(ring) != 0u) {
        __atomic_store_n(&ring->consumer_waiting, MOSAIC_INPUT_RING_WAKE_ACTIVE,
                         __ATOMIC_RELEASE);
        return 0;
    }
    return 1;
}

static inline int mosaic_input_ring_claim_consumer_wakeup(MosaicInputRing* ring) {
    if (!mosaic_input_ring_is_valid(ring)) return 0;
    uint32_t expected = MOSAIC_INPUT_RING_WAKE_ARMED;
    return __atomic_compare_exchange_n(
        &ring->consumer_waiting, &expected, MOSAIC_INPUT_RING_WAKE_POSTED,
        0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static inline void mosaic_input_ring_retry_consumer_wakeup(MosaicInputRing* ring) {
    if (!mosaic_input_ring_is_valid(ring)) return;
    uint32_t expected = MOSAIC_INPUT_RING_WAKE_POSTED;
    (void)__atomic_compare_exchange_n(
        &ring->consumer_waiting, &expected, MOSAIC_INPUT_RING_WAKE_ARMED,
        0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

static inline void mosaic_input_ring_consumer_did_wake(MosaicInputRing* ring) {
    if (!mosaic_input_ring_is_valid(ring)) return;
    __atomic_store_n(&ring->consumer_waiting, MOSAIC_INPUT_RING_WAKE_ACTIVE,
                     __ATOMIC_RELEASE);
}

#ifdef __cplusplus
}  // extern "C"
#endif
