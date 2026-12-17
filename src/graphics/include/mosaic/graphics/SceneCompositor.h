/*
 * Mosaic - shared handle/compositing layer for retained scene graphs.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Platform window shells (Win32 today, X11/Wayland later) own native windows,
 * but all view handles, scene hierarchy updates and software rendering live
 * here so every host shares the same semantics.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/graphics/SceneGraph.h>
#include <mosaic/graphics/SoftwareSceneRenderer.h>
#include <mosaic/graphics/SoftwareSurface.h>

namespace mosaic::graphics {

using SceneHandle = uint64_t;
constexpr SceneHandle kInvalidSceneHandle = 0;

class SceneCompositor {
public:
    SceneHandle createNode(SceneNodeType type = SceneNodeType::Container,
                           const SceneRect& frame = {});
    bool contains(SceneHandle handle) const;
    bool destroyNode(SceneHandle handle);

    bool frameOf(SceneHandle handle, SceneRect& frame) const;
    bool setFrame(SceneHandle handle, const SceneRect& frame);
    bool setText(SceneHandle handle, std::string_view text);
    bool setTextColor(SceneHandle handle, ColorRGBA color);
    bool setBackground(SceneHandle handle, ColorRGBA color);
    bool setBorder(SceneHandle handle, ColorRGBA color, double width);
    bool setCornerRadius(SceneHandle handle, double radius);
    bool setOpacity(SceneHandle handle, double opacity);
    bool setHidden(SceneHandle handle, bool hidden);
    bool setClipsToBounds(SceneHandle handle, bool clips);
    bool setTextAlignment(SceneHandle handle, int alignment);
    bool setFontSize(SceneHandle handle, double size);
    bool setFontFamily(SceneHandle handle, std::string_view family);
    bool setFontWeight(SceneHandle handle, int weight);
    bool setTag(SceneHandle handle, uint64_t tag);
    bool setImageRGBA(SceneHandle handle, uint32_t width, uint32_t height,
                      const uint8_t* rgba, size_t length, uint32_t bytesPerRow);
    bool addShape(SceneHandle handle, const SceneShape& shape);
    bool clearShapes(SceneHandle handle);

    bool attach(SceneHandle parent, SceneHandle child);
    bool detach(SceneHandle child);
    SceneHandle parentOf(SceneHandle child) const;
    SceneHandle rootOf(SceneHandle handle) const;
    size_t attachedCount() const;

    // Returns the tag of the topmost visible node containing the scene point.
    // Platform shells use this to route pointer events to interactive nodes.
    bool hitTest(SceneHandle root, double x, double y, uint64_t& tag) const;

    bool render(SceneHandle root, SoftwareSurface& surface,
                ColorRGBA clearColor = ColorRGBA{255, 255, 255, 255},
                SceneRenderStats* stats = nullptr) const;

private:
    SceneNodePtr nodeLocked(SceneHandle handle) const;

    mutable std::mutex mutex_;
    std::unordered_map<SceneHandle, SceneNodePtr> nodes_;
    std::unordered_map<SceneHandle, SceneHandle> parentByNode_;
    SceneHandle nextHandle_ = 0x53434E4500000001ULL;
};

}  // namespace mosaic::graphics
