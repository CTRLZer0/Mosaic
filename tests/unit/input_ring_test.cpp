/*
 * Mosaic — low-latency guest input ring tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/core/InputRing.h>

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "input ring failure: " << message << '\n';
        std::exit(1);
    }
}

std::unique_ptr<MosaicInputRing> freshRing() {
    auto ring = std::make_unique<MosaicInputRing>();
    mosaic_input_ring_initialize(ring.get());
    require(mosaic_input_ring_is_valid(ring.get()), "initialized ring validates");
    require(ring->version == MOSAIC_INPUT_RING_VERSION,
            "initialized ring publishes current ABI version");
    require(ring->record_size == sizeof(MosaicInputRingRecord),
            "initialized ring publishes exact record size");
    return ring;
}

MosaicInputRingRecord record(uint32_t kind, double x = 0.0) {
    MosaicInputRingRecord value{};
    value.kind = kind;
    value.x = x;
    return value;
}

}  // namespace

int main() {
    static_assert(MOSAIC_INPUT_RING_VERSION == 2u,
                  "sidecar metadata requires ring ABI v2");
    static_assert(sizeof(MosaicInputRingRecord) == 168,
                  "input ring record ABI changed unexpectedly");

    {
        auto ring = freshRing();
        MosaicInputRingRecord input = record(MOSAIC_INPUT_RING_KIND_MOUSE_DOWN, 42.5);
        input.buttons = 1;
        require(mosaic_input_ring_push(ring.get(), &input) == 1, "first record publishes");
        require(mosaic_input_ring_pending(ring.get()) == 1, "pending count increments");

        MosaicInputRingRecord output{};
        require(mosaic_input_ring_pop(ring.get(), &output) == 1, "published record is readable");
        require(output.sequence == 1 && output.kind == input.kind &&
                    output.buttons == 1 && output.x == 42.5,
                "record payload and monotonic sequence survive transport");
        require(mosaic_input_ring_pending(ring.get()) == 0, "pop advances consumer");
    }

    {
        auto ring = freshRing();
        MosaicInputRingRecord input = record(MOSAIC_INPUT_RING_KIND_KEY_DOWN);
        constexpr char token[] = "46a4e134-6105-4cd4-b81e-dfaad15f1440";
        input.flags = MOSAIC_INPUT_RING_FLAG_TEXT_SIDECAR;
        input.character_length = static_cast<uint32_t>(sizeof(token) - 1);
        std::memcpy(input.characters, token, sizeof(token) - 1);
        input.key_code = 36;

        require(mosaic_input_ring_push(ring.get(), &input) == 1,
                "sidecar reference publishes as an ordinary critical record");
        MosaicInputRingRecord output{};
        require(mosaic_input_ring_pop(ring.get(), &output) == 1,
                "sidecar reference remains FIFO-readable");
        require((output.flags & MOSAIC_INPUT_RING_FLAG_TEXT_SIDECAR) != 0,
                "sidecar flag survives cross-process record copy");
        require(output.character_length == sizeof(token) - 1,
                "sidecar token length survives transport");
        require(std::memcmp(output.characters, token, sizeof(token) - 1) == 0,
                "sidecar token bytes survive transport");
        require(output.key_code == 36 && output.sequence == 1,
                "sidecar metadata does not disturb key payload or sequence");
    }

    {
        auto ring = freshRing();
        MosaicInputRingRecord move = record(MOSAIC_INPUT_RING_KIND_MOUSE_MOVE);
        const uint64_t softLimit =
            MOSAIC_INPUT_RING_CAPACITY - MOSAIC_INPUT_RING_CRITICAL_RESERVE;
        for (uint64_t index = 0; index < softLimit; ++index) {
            move.x = static_cast<double>(index);
            require(mosaic_input_ring_push(ring.get(), &move) == 1,
                    "coalescible traffic fills only its allowed region");
        }
        require(mosaic_input_ring_push(ring.get(), &move) == 0,
                "motion is dropped before consuming critical reserve");

        MosaicInputRingRecord critical = record(MOSAIC_INPUT_RING_KIND_MOUSE_UP);
        for (uint32_t index = 0; index < MOSAIC_INPUT_RING_CRITICAL_RESERVE; ++index) {
            require(mosaic_input_ring_push(ring.get(), &critical) == 1,
                    "critical transitions can consume reserved slots");
        }
        require(mosaic_input_ring_pending(ring.get()) == MOSAIC_INPUT_RING_CAPACITY,
                "critical reserve can fill the ring exactly");
        require(mosaic_input_ring_push(ring.get(), &critical) == 0,
                "full ring never overwrites unread input");
        require(__atomic_load_n(&ring->dropped_records, __ATOMIC_RELAXED) == 2,
                "overflow diagnostics count rejected records");
    }

    {
        auto ring = freshRing();
        for (uint64_t index = 0; index < MOSAIC_INPUT_RING_CAPACITY * 2ull + 17ull; ++index) {
            MosaicInputRingRecord input = record(MOSAIC_INPUT_RING_KIND_KEY_DOWN,
                                                  static_cast<double>(index));
            require(mosaic_input_ring_push(ring.get(), &input) == 1,
                    "push succeeds while consumer keeps pace");
            MosaicInputRingRecord output{};
            require(mosaic_input_ring_pop(ring.get(), &output) == 1,
                    "pop succeeds across ring wraparound");
            require(output.sequence == index + 1 && output.x == input.x,
                    "wraparound preserves sequence and payload");
        }
    }

    std::cout << "mosaic input ring tests passed\n";
    return 0;
}
