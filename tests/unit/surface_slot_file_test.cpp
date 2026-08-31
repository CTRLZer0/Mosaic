/*
 * Mosaic — SurfaceSlot mapped writer contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies the toolkit-neutral double-buffered BGRA transport shared by
 *         Qt, Android and future guest adapters.
 * Changelog:
 * - 2026-08-31: initial writer, generation, resize and cleanup contracts.
 */
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <vector>

#include <unistd.h>

#include <mosaic/core/SurfaceSlot.h>
#include <mosaic/core/SurfaceSlotFile.h>

#include "TestSupport.h"

namespace {

std::vector<uint8_t> readAll(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(input),
                                std::istreambuf_iterator<char>());
}

std::span<const uint8_t> publishedBuffer(const std::vector<uint8_t>& bytes,
                                         uint32_t generation) {
    const auto* header = reinterpret_cast<const MosaicSurfaceSlotHeader*>(bytes.data());
    const size_t offset = MosaicSurfaceSlotPixelOffsetForGeneration(
        generation, header->height, header->stride, bytes.size());
    const size_t count = MosaicSurfaceSlotBufferBytes(header->height, header->stride);
    require(offset <= bytes.size() && count <= bytes.size() - offset,
            "published SurfaceSlot buffer is in bounds");
    return std::span<const uint8_t>(bytes.data() + offset, count);
}

}  // namespace

int main() {
    using mosaic::core::SurfaceSlotFile;

    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-surface-slot-test-" + std::to_string(getpid()));
    std::filesystem::create_directories(root);
    const auto path = root / "slot.bgra";

    SurfaceSlotFile slot;
    require(static_cast<bool>(slot.open(path, 0x1234u, 2, 2)),
            "SurfaceSlot writer opens a bounded double-buffered file");
    require(slot.valid() && slot.generation() == 0 &&
                slot.width() == 2 && slot.height() == 2 && slot.stride() == 8,
            "new SurfaceSlot exposes dimensions and starts unpublished");

    auto initial = readAll(path);
    require(initial.size() == MosaicSurfaceSlotDoubleByteCount(2, 8),
            "SurfaceSlot file contains two BGRA buffers");
    const auto* initialHeader = reinterpret_cast<const MosaicSurfaceSlotHeader*>(initial.data());
    require(MosaicSurfaceSlotHeaderIsValid(initialHeader, initial.size()) &&
                initialHeader->window_key == 0x1234u && initialHeader->generation == 0,
            "SurfaceSlot header uses the existing Mosaic wire contract");

    const std::array<uint8_t, 16> first = {
        1, 2, 3, 4, 5, 6, 7, 8,
        9, 10, 11, 12, 13, 14, 15, 16,
    };
    require(static_cast<bool>(slot.publishBGRA(first, 8)) && slot.generation() == 1,
            "first SurfaceSlot frame publishes generation one");
    auto afterFirst = readAll(path);
    require(std::equal(first.begin(), first.end(), publishedBuffer(afterFirst, 1).begin()),
            "generation one points at the first BGRA frame");

    const std::array<uint8_t, 16> second = {
        31, 32, 33, 34, 35, 36, 37, 38,
        39, 40, 41, 42, 43, 44, 45, 46,
    };
    require(static_cast<bool>(slot.publishBGRA(second, 8)) && slot.generation() == 2,
            "second SurfaceSlot frame advances generation");
    auto afterSecond = readAll(path);
    require(std::equal(second.begin(), second.end(), publishedBuffer(afterSecond, 2).begin()),
            "generation two selects the alternate BGRA buffer");
    require(std::equal(first.begin(), first.end(), publishedBuffer(afterSecond, 1).begin()),
            "double buffering preserves the previous frame while publishing the next one");

    require(static_cast<bool>(slot.resize(3, 2)) && slot.generation() == 0 &&
                slot.width() == 3 && slot.height() == 2 && slot.stride() == 12,
            "SurfaceSlot resize remaps the same identity and invalidates stale generations");
    auto resized = readAll(path);
    const auto* resizedHeader = reinterpret_cast<const MosaicSurfaceSlotHeader*>(resized.data());
    require(MosaicSurfaceSlotHeaderIsValid(resizedHeader, resized.size()) &&
                resizedHeader->window_key == 0x1234u && resizedHeader->generation == 0 &&
                resized.size() == MosaicSurfaceSlotDoubleByteCount(2, 12),
            "resized SurfaceSlot preserves window key and exact double-buffer size");

    const std::array<uint8_t, 24> third = {
        51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62,
        63, 64, 65, 66, 67, 68, 69, 70, 71, 72, 73, 74,
    };
    require(static_cast<bool>(slot.publishBGRA(third, 12)) && slot.generation() == 1,
            "resized SurfaceSlot accepts a new first frame");
    auto afterResizeFrame = readAll(path);
    require(std::equal(third.begin(), third.end(), publishedBuffer(afterResizeFrame, 1).begin()),
            "resized SurfaceSlot publishes correct BGRA contents");

    slot.remove();
    require(!std::filesystem::exists(path),
            "SurfaceSlot remove releases mapping and deletes the transient frame file");
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    return 0;
}
