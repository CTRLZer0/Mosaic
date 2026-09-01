/*
 * Mosaic — deterministic software raster surface.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded RGBA8 CPU framebuffer used by the software graphics backend
 * and differential/offscreen rendering tests.
 * Changelog:
 * - 2026-08-30: initial RGBA8 surface implementation contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace mosaic::graphics {

class SoftwareSurface {
public:
    static constexpr uint32_t kBytesPerPixel = 4;
    static constexpr uint32_t kMaximumDimension = 16384;
    static constexpr size_t kMaximumBytes = 256u * 1024u * 1024u;

    bool resize(uint32_t width, uint32_t height);
    void reset() noexcept;
    void clear(uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha) noexcept;

    bool writePixel(uint32_t x, uint32_t y,
                    uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha) noexcept;
    bool readPixel(uint32_t x, uint32_t y, uint8_t (&rgba)[4]) const noexcept;

    uint32_t width() const noexcept { return width_; }
    uint32_t height() const noexcept { return height_; }
    size_t rowBytes() const noexcept { return static_cast<size_t>(width_) * kBytesPerPixel; }
    std::span<uint8_t> bytes() noexcept { return pixels_; }
    std::span<const uint8_t> bytes() const noexcept { return pixels_; }

private:
    size_t pixelOffset(uint32_t x, uint32_t y) const noexcept;

    uint32_t width_ = 0;
    uint32_t height_ = 0;
    std::vector<uint8_t> pixels_;
};

}  // namespace mosaic::graphics
