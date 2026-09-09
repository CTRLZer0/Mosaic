/*
 * Mosaic — mapped cross-process surface slot writer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: owns the existing SurfaceSlot mmap/file lifecycle and publishes
 *         double-buffered BGRA frames with release/acquire generations.
 *         Runtime/toolkit adapters reuse this class instead of duplicating
 *         ftruncate/mmap/generation logic.
 * Changelog:
 * - 2026-08-31: initial shared writer extracted for Android and guest adapters.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>

#include <mosaic/core/Status.h>

namespace mosaic::core {

class SurfaceSlotFile {
public:
    SurfaceSlotFile() = default;
    ~SurfaceSlotFile();

    SurfaceSlotFile(const SurfaceSlotFile&) = delete;
    SurfaceSlotFile& operator=(const SurfaceSlotFile&) = delete;
    SurfaceSlotFile(SurfaceSlotFile&& other) noexcept;
    SurfaceSlotFile& operator=(SurfaceSlotFile&& other) noexcept;

    /// Opens or creates one slot path and maps a double-buffered BGRA image.
    /// Reopening the same object safely replaces the previous mapping.
    core::Status open(std::filesystem::path path,
                      uint64_t windowKey,
                      uint32_t width,
                      uint32_t height,
                      uint32_t stride = 0);

    /// Resizes the existing slot while preserving path/window identity. The
    /// generation returns to zero, so readers wait for the first new frame.
    core::Status resize(uint32_t width,
                        uint32_t height,
                        uint32_t stride = 0);

    /// Copies one BGRA frame into the inactive slot buffer and publishes the
    /// next generation with release ordering. sourceStride may exceed width*4.
    core::Status publishBGRA(std::span<const uint8_t> pixels,
                             uint32_t sourceStride);

    void close() noexcept;
    void remove() noexcept;

    bool valid() const noexcept { return mapping_ != nullptr && fd_ != -1; }
    const std::filesystem::path& path() const noexcept { return path_; }
    uint64_t windowKey() const noexcept { return windowKey_; }
    uint32_t width() const noexcept { return width_; }
    uint32_t height() const noexcept { return height_; }
    uint32_t stride() const noexcept { return stride_; }
    uint32_t generation() const noexcept;
    size_t mappedLength() const noexcept { return mappedLength_; }

private:
    core::Status remap(uint32_t width, uint32_t height, uint32_t stride);
    void moveFrom(SurfaceSlotFile&& other) noexcept;

    std::filesystem::path path_;
    intptr_t fd_ = -1;
    void* mappingObject_ = nullptr;
    void* mapping_ = nullptr;
    size_t mappedLength_ = 0;
    uint64_t windowKey_ = 0;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t stride_ = 0;
};

}  // namespace mosaic::core
