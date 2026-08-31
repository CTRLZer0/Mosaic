/*
 * Mosaic — XEC in-flight ownership tests
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECInFlightOwnership.h>

#include <array>
#include <cassert>
#include <string>

using namespace mosaic::exec;

int main() {
    XECInFlightOwnership ownership(8);
    std::string diagnostic;

    const std::array first = {0u, 1u};
    assert(ownership.reserve(1, first, {}, diagnostic));
    assert(ownership.ownedContextCount() == 2);
    assert(ownership.owner(0) == 1);

    const std::array overlap = {1u, 2u};
    assert(!ownership.reserve(2, overlap, {}, diagnostic));
    assert(ownership.owner(2) == 0);
    assert(ownership.ownedContextCount() == 2);

    const std::array duplicate = {3u, 3u};
    assert(!ownership.reserve(2, duplicate, {}, diagnostic));
    assert(ownership.owner(3) == 0);

    const std::array readerA = {2u};
    const std::array readerB = {3u};
    assert(ownership.reserve(2, readerA, {.readsMemory = true}, diagnostic));
    assert(ownership.reserve(3, readerB, {.readsMemory = true}, diagnostic));
    assert(ownership.memoryReaderCount() == 2);

    const std::array writer = {4u};
    assert(!ownership.reserve(4, writer, {.writesMemory = true}, diagnostic));
    assert(ownership.memoryWriterTicket() == 0);

    ownership.release(2, readerA, {.readsMemory = true});
    assert(ownership.memoryReaderCount() == 1);
    ownership.release(3, readerB, {.readsMemory = true});
    assert(ownership.memoryReaderCount() == 0);

    assert(ownership.reserve(4, writer, {.writesMemory = true}, diagnostic));
    assert(ownership.memoryWriterTicket() == 4);
    const std::array blockedReader = {5u};
    assert(!ownership.reserve(5, blockedReader, {.readsMemory = true}, diagnostic));

    ownership.release(4, writer, {.writesMemory = true});
    assert(ownership.memoryWriterTicket() == 0);
    assert(ownership.reserve(5, blockedReader, {.readsMemory = true}, diagnostic));

    // Release is idempotent: stale cleanup cannot decrement the memory-reader
    // count or clear ownership belonging to another ticket.
    ownership.release(5, blockedReader, {.readsMemory = true});
    assert(ownership.memoryReaderCount() == 0);
    ownership.release(5, blockedReader, {.readsMemory = true});
    assert(ownership.memoryReaderCount() == 0);

    ownership.release(1, first, {});
    assert(ownership.ownedContextCount() == 0);

    const std::array outOfRange = {8u};
    assert(!ownership.reserve(6, outOfRange, {}, diagnostic));
    assert(ownership.ownedContextCount() == 0);
    assert(!ownership.reserve(0, first, {}, diagnostic));

    ownership.reset();
    assert(ownership.ownedContextCount() == 0);
    assert(ownership.memoryReaderCount() == 0);
    assert(ownership.memoryWriterTicket() == 0);
    return 0;
}
