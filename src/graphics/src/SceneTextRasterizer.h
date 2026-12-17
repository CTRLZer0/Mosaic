/*
 * Mosaic - portable single-line text shaping/rasterization for the scene
 * renderer.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Windows uses DirectWrite for hinted, anti-aliased glyphs; platforms without
 * a native text backend fall back to the deterministic built-in bitmap font.
 * The scene renderer only consumes coverage bitmaps, so layout and blending
 * stay identical across hosts.
 */
#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace mosaic::graphics::detail {

struct RasterizedTextLine {
    uint32_t width = 0;
    uint32_t height = 0;
    // Bitmap placement relative to the line layout origin (top-left).
    int32_t originX = 0;
    int32_t originY = 0;
    double advance = 0.0;
    double lineHeight = 0.0;
    // Row-major 8-bit coverage (0..255), width * height bytes.
    std::vector<uint8_t> alpha;
};

double measureTextLineWidth(std::string_view utf8, double fontSize,
                            std::string_view fontFamily = {},
                            int fontWeight = 400);

double textLineHeightForFont(double fontSize,
                             std::string_view fontFamily = {},
                             int fontWeight = 400);

bool rasterizeTextLine(std::string_view utf8, double fontSize,
                       RasterizedTextLine& out,
                       std::string_view fontFamily = {},
                       int fontWeight = 400);

}  // namespace mosaic::graphics::detail
