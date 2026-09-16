#define MOSAIC_TEST_WIN32_PROVIDER_MEMORY 1
#include "src/runtime/src/windows/Win32ProviderMemory.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <limits>
#include <vector>

int main() {
    using mosaic::core::StatusCode;
    using mosaic::exec::AArch64GuestMemoryRegion;
    using mosaic::exec::AArch64GuestServiceCallFrame;
    using mosaic::exec::GuestMemoryAccess;
    using mosaic::runtime::detail::checkedGuestRelativeAddress;
    using mosaic::runtime::detail::copyGuestBytes;

    AArch64GuestServiceCallFrame emptyFrame{};
    std::vector<uint8_t> output;
    const auto unmapped = copyGuestBytes(emptyFrame, 0x1000, std::numeric_limits<size_t>::max() / 2,
                                         output, "unmapped probe");
    assert(unmapped.code == StatusCode::InvalidFormat);
    assert(output.empty());
    std::array<uint8_t, 2> first{{1, 2}};
    std::array<uint8_t, 2> second{{3, 4}};
    std::array<AArch64GuestMemoryRegion, 2> regions{{
        {0x2000, first.data(), first.size(), GuestMemoryAccess::Read},
        {0x2002, second.data(), second.size(), GuestMemoryAccess::Read},
    }};
    AArch64GuestServiceCallFrame splitFrame{};
    splitFrame.memory = regions;

    const auto copied = copyGuestBytes(splitFrame, 0x2000, 4, output, "split range");
    assert(copied);
    assert((output == std::vector<uint8_t>{1, 2, 3, 4}));

    const auto gap = copyGuestBytes(splitFrame, 0x2001, 5, output, "gap range");
    assert(gap.code == StatusCode::InvalidFormat);
    assert(output.empty());

    std::array<AArch64GuestMemoryRegion, 1> unbacked{{
        {0x3000, nullptr, 32, GuestMemoryAccess::Read | GuestMemoryAccess::Write},
    }};
    AArch64GuestServiceCallFrame unbackedFrame{};
    unbackedFrame.memory = unbacked;
    assert(mosaic::runtime::detail::readableGuestBytes(unbackedFrame, 0x3001, 4) == nullptr);
    assert(mosaic::runtime::detail::writableGuestBytes(unbackedFrame, 0x3001, 4) == nullptr);

    uint64_t relative = 0;
    assert(checkedGuestRelativeAddress(0x1000, 16, -8, relative));
    assert(relative == 0x1008);
    assert(!checkedGuestRelativeAddress(UINT64_MAX - 3, 8, 0, relative));
    assert(!checkedGuestRelativeAddress(4, 0, -8, relative));
    assert(!checkedGuestRelativeAddress(UINT64_MAX - 4, 0, 8, relative));
    assert(!checkedGuestRelativeAddress(0, 0, INT64_MIN, relative));
    return 0;
}
