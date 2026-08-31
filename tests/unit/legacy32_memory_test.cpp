/*
 * Mosaic — legacy ARM32 memory contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/GuestAddressSpace.h>

#include <array>
#include <cassert>
#include <cstdint>

using namespace mosaic::legacy32;

int main() {
    GuestAddressSpace memory;

    assert(memory.map(0x1000, 0x2000,
                      MemoryAccess::Read | MemoryAccess::Write));
    assert(!memory.map(0x1800, 0x1000, MemoryAccess::Read));
    assert(!memory.map(0xfffff000U, 0x2000, MemoryAccess::Read));

    const std::array<uint8_t, 6> payload = {'m', 'o', 's', 'a', 'i', 'c'};
    assert(memory.write(0x1100, payload));

    std::array<uint8_t, 6> copy{};
    assert(memory.read(0x1100, copy));
    assert(copy == payload);

    {
        GuestAddressSpace::ReadLease lease;
        assert(memory.pinRead(0x1100, payload.size(), lease));
        assert(lease.bytes().size() == payload.size());
        assert(lease.bytes()[0] == 'm');
        assert(lease.bytes()[5] == 'c');
    }

    {
        GuestAddressSpace::WriteLease lease;
        assert(memory.pinWrite(0x1100, payload.size(), lease));
        lease.bytes()[0] = 'M';
    }
    assert(memory.read(0x1100, copy));
    assert(copy[0] == 'M');

    assert(memory.protect(0x1000, 0x2000, MemoryAccess::Read));
    assert(!memory.write(0x1100, payload));
    assert(memory.read(0x1100, copy));

    assert(memory.committedBytes() == 0x2000);
    assert(memory.unmap(0x1000, 0x2000));
    assert(memory.committedBytes() == 0);
    assert(!memory.read(0x1100, copy));

    return 0;
}
