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
    static_assert(MOSAIC_INPUT_RING_VERSION == 3u,
                  "edge-triggered wakeups require ring ABI v3");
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
        require(!mosaic_input_ring_consumer_is_ready(ring.get()),
                "fresh ring does not advertise an unattached consumer");
        mosaic_input_ring_set_consumer_ready(ring.get(), 1);
        require(mosaic_input_ring_consumer_is_ready(ring.get()),
                "consumer readiness is published cross-process");
        require(mosaic_input_ring_prepare_consumer_sleep(ring.get()) == 1,
                "empty ready consumer arms for sleep");
        require(MOSAIC_ATOMIC_LOAD(&ring->consumer_waiting, MOSAIC_ORDER_ACQUIRE) ==
                    MOSAIC_INPUT_RING_WAKE_ARMED,
                "sleep handshake publishes ARMED");

        MosaicInputRingRecord input = record(MOSAIC_INPUT_RING_KIND_KEY_DOWN);
        require(mosaic_input_ring_push(ring.get(), &input) == 1,
                "producer publishes after consumer arms");
        require(mosaic_input_ring_claim_consumer_wakeup(ring.get()) == 1,
                "first producer claims the idle-period doorbell");
        require(MOSAIC_ATOMIC_LOAD(&ring->consumer_waiting, MOSAIC_ORDER_ACQUIRE) ==
                    MOSAIC_INPUT_RING_WAKE_POSTED,
                "claimed doorbell transitions to POSTED");
        require(mosaic_input_ring_claim_consumer_wakeup(ring.get()) == 0,
                "additional records cannot duplicate an in-flight doorbell");

        mosaic_input_ring_retry_consumer_wakeup(ring.get());
        require(MOSAIC_ATOMIC_LOAD(&ring->consumer_waiting, MOSAIC_ORDER_ACQUIRE) ==
                    MOSAIC_INPUT_RING_WAKE_ARMED,
                "failed notification can re-arm the next producer attempt");
        require(mosaic_input_ring_claim_consumer_wakeup(ring.get()) == 1,
                "re-armed notification can be claimed again");
        mosaic_input_ring_consumer_did_wake(ring.get());
        require(MOSAIC_ATOMIC_LOAD(&ring->consumer_waiting, MOSAIC_ORDER_ACQUIRE) ==
                    MOSAIC_INPUT_RING_WAKE_ACTIVE,
                "consumer callback returns the handshake to ACTIVE");
    }

    {
        auto ring = freshRing();
        mosaic_input_ring_set_consumer_ready(ring.get(), 1);
        MosaicInputRingRecord input = record(MOSAIC_INPUT_RING_KIND_MOUSE_DOWN);
        require(mosaic_input_ring_push(ring.get(), &input) == 1,
                "race test has pending work before sleep arm");
        require(mosaic_input_ring_prepare_consumer_sleep(ring.get()) == 0,
                "consumer refuses sleep when the arm/recheck observes work");
        require(MOSAIC_ATOMIC_LOAD(&ring->consumer_waiting, MOSAIC_ORDER_ACQUIRE) ==
                    MOSAIC_INPUT_RING_WAKE_ACTIVE,
                "failed sleep arm clears the doorbell state");
        mosaic_input_ring_set_consumer_ready(ring.get(), 0);
        require(!mosaic_input_ring_consumer_is_ready(ring.get()),
                "detached consumer disables fast-path readiness");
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
        require(MOSAIC_ATOMIC_LOAD(&ring->dropped_records, MOSAIC_ORDER_RELAXED) == 2,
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
