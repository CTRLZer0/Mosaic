/*
 * Mosaic — mapped-image translation tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/core/CheckedArithmetic.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>

#include <cstdlib>
#include <iostream>
#include <limits>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "mapped-image translation failure: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main(int argc, char** argv) {
    using namespace mosaic::loader;
    require(argc > 0 && argv[0] != nullptr, "test executable path is available");

    constexpr uint64_t kMaximum = std::numeric_limits<uint64_t>::max();
    static_assert(mosaic::core::rangeFits(uint64_t{0}, uint64_t{0}, uint64_t{0}));
    static_assert(mosaic::core::rangeFits(uint32_t{8}, uint64_t{8}, size_t{16}));
    static_assert(!mosaic::core::rangeFits(kMaximum, uint64_t{1}, kMaximum));

    uint64_t checked = 0;
    require(mosaic::core::checkedAdd(uint64_t{40}, uint64_t{2}, checked) && checked == 42,
            "checked addition preserves ordinary arithmetic");
    require(!mosaic::core::checkedAdd(kMaximum, uint64_t{1}, checked),
            "checked addition rejects overflow");
    require(mosaic::core::checkedMultiply(uint64_t{6}, uint64_t{7}, checked) && checked == 42,
            "checked multiplication preserves ordinary arithmetic");
    require(!mosaic::core::checkedMultiply(kMaximum, uint64_t{2}, checked),
            "checked multiplication rejects overflow");

    MachOLoader loader;
    MappedImage image;
    const auto status = loader.materializeImage(argv[0], 0, image);
    require(static_cast<bool>(status), "test executable materializes");

    const SegmentInfo* fileBacked = nullptr;
    for (const auto& segment : image.info().segments) {
        if (segment.name != "__PAGEZERO" && segment.fileSize >= 8) {
            fileBacked = &segment;
            break;
        }
    }
    require(fileBacked != nullptr, "fixture contains a file-backed segment");

    const auto first = image.offsetForFileOffset(fileBacked->fileOffset, 8);
    require(first.has_value(), "segment file offset maps into normalized memory");
    require(*first == fileBacked->virtualAddress - image.preferredBaseAddress(),
            "file-offset mapping preserves segment VM displacement");

    const uint64_t lastEight = fileBacked->fileOffset + fileBacked->fileSize - 8;
    const auto tail = image.offsetForFileOffset(lastEight, 8);
    require(tail.has_value(), "last complete file-backed word maps successfully");
    require(!image.offsetForFileOffset(lastEight, 9).has_value(),
            "mapping rejects a range that crosses the file-backed segment boundary");

    const auto runtime = image.runtimeAddressForFileOffset(fileBacked->fileOffset);
    require(runtime.has_value() && *runtime == image.loadAddress() + *first,
            "runtime file-offset translation agrees with normalized offset");

    // Repeat the same lookups to exercise the thread-local segment cache. The
    // semantic result must not change when the fast path is hit.
    for (int iteration = 0; iteration < 1024; ++iteration) {
        require(image.offsetForFileOffset(fileBacked->fileOffset, 8) == first,
                "cached file-offset lookup remains stable");
        require(image.offsetForVMAddress(fileBacked->virtualAddress, 8) == first,
                "cached VM lookup remains stable");
    }

    require(!image.offsetForFileOffset(kMaximum, 1).has_value(),
            "out-of-range file offsets fail closed");
    require(!image.offsetForVMAddress(kMaximum, 1).has_value(),
            "out-of-range VM addresses fail closed");

    std::cout << "mosaic mapped-image translation tests passed\n";
    return 0;
}
