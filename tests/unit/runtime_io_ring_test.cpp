/*
 * Mosaic — runtime interactive I/O ring tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: FIFO/wraparound/backpressure/EOF/signal/resize ABI contracts.
 * Changelog: 2026-08-29 — initial coverage.
 */
#include <mosaic/core/RuntimeIORing.h>

#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {
void require(bool value, const char* message) {
    if (!value) {
        std::cerr << "runtime-io-ring test failed: " << message << '\n';
        std::abort();
    }
}
}

int main() {
    auto ring = std::make_unique<MosaicRuntimeIORing>();
    mosaic_runtime_io_ring_initialize(ring.get(), 120, 40);
    require(mosaic_runtime_io_ring_is_valid(ring.get()), "initialized ring is valid");

    uint16_t columns = 0, rows = 0, width = 0, height = 0;
    require(mosaic_runtime_io_terminal_size(ring.get(), &columns, &rows, &width, &height) == 0,
            "initial resize generation");
    require(columns == 120 && rows == 40, "initial terminal geometry");

    require(mosaic_runtime_io_write_stdin(ring.get(), "hello", 5) == 5, "write stdin");
    char small[4]{};
    require(mosaic_runtime_io_read_stdin(ring.get(), small, 3) == 3 &&
                std::string(small, 3) == "hel",
            "partial stdin read");
    require(mosaic_runtime_io_pending_stdin(ring.get()) == 2, "pending stdin count");

    std::vector<unsigned char> fill(MOSAIC_RUNTIME_IO_BYTE_CAPACITY, 0x5a);
    const size_t accepted = mosaic_runtime_io_write_stdin(ring.get(), fill.data(), fill.size());
    require(accepted == MOSAIC_RUNTIME_IO_BYTE_CAPACITY - 2, "bounded partial write at capacity");
    require(mosaic_runtime_io_write_stdin(ring.get(), "x", 1) == 0, "full ring backpressure");

    std::vector<unsigned char> drained(MOSAIC_RUNTIME_IO_BYTE_CAPACITY);
    const size_t count = mosaic_runtime_io_read_stdin(ring.get(), drained.data(), drained.size());
    require(count == MOSAIC_RUNTIME_IO_BYTE_CAPACITY, "drain full wrapped ring");
    require(drained[0] == 'l' && drained[1] == 'o', "preserve pre-wrap bytes");
    for (size_t index = 2; index < count; ++index) require(drained[index] == 0x5a, "preserve fill bytes");

    mosaic_runtime_io_close_stdin(ring.get());
    require(mosaic_runtime_io_stdin_closed(ring.get()), "publish stdin EOF");
    require(mosaic_runtime_io_write_stdin(ring.get(), "late", 4) == 0, "reject bytes after EOF");

    for (size_t index = 0; index < MOSAIC_RUNTIME_IO_SIGNAL_CAPACITY; ++index) {
        require(mosaic_runtime_io_send_signal(ring.get(), MOSAIC_RUNTIME_IO_SIGNAL_INTERRUPT),
                "fill signal lane");
    }
    require(!mosaic_runtime_io_send_signal(ring.get(), MOSAIC_RUNTIME_IO_SIGNAL_TERMINATE),
            "signal lane backpressure");
    MosaicRuntimeIOSignal signal{};
    require(mosaic_runtime_io_take_signal(ring.get(), &signal) &&
                signal == MOSAIC_RUNTIME_IO_SIGNAL_INTERRUPT,
            "signal FIFO");
    require(mosaic_runtime_io_send_signal(ring.get(), MOSAIC_RUNTIME_IO_SIGNAL_TERMINATE),
            "signal slot reusable after drain");

    require(mosaic_runtime_io_resize(ring.get(), 132, 43, 1320, 860), "resize terminal");
    const uint64_t generation = mosaic_runtime_io_terminal_size(
        ring.get(), &columns, &rows, &width, &height);
    require(generation == 1 && columns == 132 && rows == 43 && width == 1320 && height == 860,
            "resize state published atomically by generation");
    require(!mosaic_runtime_io_resize(ring.get(), 0, 43, 0, 0), "reject invalid resize");

    std::cout << "runtime I/O ring tests passed\n";
    return 0;
}
