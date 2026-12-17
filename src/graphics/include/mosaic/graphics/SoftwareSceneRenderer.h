/*
 * Mosaic - deterministic CPU renderer for the retained scene graph.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: portable software rasterizer (rectangles, rounded panels, borders,
 * images, bitmap text) used by Win32/Linux/headless presenters until a GPU
 * Skia/Cairo/ANGLE backend replaces it behind the same API.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include <mosaic/graphics/SceneGraph.h>
#include <mosaic/graphics/SoftwareSurface.h>

namespace mosaic::graphics {

struct SceneRenderStats {
    size_t nodesVisited = 0;
    size_t nodesRendered = 0;
};

class SoftwareSceneRenderer {
public:
    static bool render(const SceneNode& root, SoftwareSurface& surface,
                       ColorRGBA clearColor = ColorRGBA{255, 255, 255, 255},
                       SceneRenderStats* stats = nullptr);

    static uint32_t measureTextWidth(std::string_view text, double fontSize);
    static uint32_t textLineHeight(double fontSize);
};

}  // namespace mosaic::graphics
