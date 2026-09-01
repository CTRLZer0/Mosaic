/*
 * Mosaic — deterministic software raster surface.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded RGBA8 CPU framebuffer implementation.
 * Changelog:
 * - 2026-08-30: make reset release storage without a potentially throwing shrink.
 * - 2026-08-30: initial implementation with overflow-safe allocation.
 */
#include <mosaic/graphics/SoftwareSurface.h>

#include <limits>

namespace mosaic::graphics {

bool SoftwareSurface::resize(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0 ||
        width > kMaximumDimension || height > kMaximumDimension) {
        return false;
    }

    const size_t widthBytes = static_cast<size_t>(width) * kBytesPerPixel;
    if (widthBytes / kBytesPerPixel != width) return false;
    if (height > std::numeric_limits<size_t>::max() / widthBytes) return false;
    const size_t totalBytes = widthBytes * static_cast<size_t>(height);
    if (totalBytes == 0 || totalBytes > kMaximumBytes) return false;

    try {
        std::vector<uint8_t> replacement(totalBytes, 0);
        pixels_.swap(replacement);
    } catch (...) {
        return false;
    }
    width_ = width;
    height_ = height;
    return true;
}

void SoftwareSurface::reset() noexcept {
    std::vector<uint8_t> empty;
    pixels_.swap(empty);
    width_ = 0;
    height_ = 0;
}

void SoftwareSurface::clear(uint8_t red, uint8_t green,
                            uint8_t blue, uint8_t alpha) noexcept {
    for (size_t offset = 0; offset + 3 < pixels_.size(); offset += kBytesPerPixel) {
        pixels_[offset + 0] = red;
        pixels_[offset + 1] = green;
        pixels_[offset + 2] = blue;
        pixels_[offset + 3] = alpha;
    }
}

size_t SoftwareSurface::pixelOffset(uint32_t x, uint32_t y) const noexcept {
    return static_cast<size_t>(y) * rowBytes() +
           static_cast<size_t>(x) * kBytesPerPixel;
}

bool SoftwareSurface::writePixel(uint32_t x, uint32_t y,
                                 uint8_t red, uint8_t green,
                                 uint8_t blue, uint8_t alpha) noexcept {
    if (x >= width_ || y >= height_) return false;
    const size_t offset = pixelOffset(x, y);
    if (offset + 3 >= pixels_.size()) return false;
    pixels_[offset + 0] = red;
    pixels_[offset + 1] = green;
    pixels_[offset + 2] = blue;
    pixels_[offset + 3] = alpha;
    return true;
}

bool SoftwareSurface::readPixel(uint32_t x, uint32_t y, uint8_t (&rgba)[4]) const noexcept {
    if (x >= width_ || y >= height_) return false;
    const size_t offset = pixelOffset(x, y);
    if (offset + 3 >= pixels_.size()) return false;
    rgba[0] = pixels_[offset + 0];
    rgba[1] = pixels_[offset + 1];
    rgba[2] = pixels_[offset + 2];
    rgba[3] = pixels_[offset + 3];
    return true;
}

}  // namespace mosaic::graphics
