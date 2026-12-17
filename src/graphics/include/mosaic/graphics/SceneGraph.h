/*
 * Mosaic - platform-neutral retained 2D scene graph.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: portable UI scene model shared by host window presenters. The
 * renderer consumes this graph; platform shells only own native windows and
 * input/presentation. Keeping scene data independent from HWND/X11/Wayland
 * lets Windows, Linux and headless test runs share the exact same layout and
 * drawing semantics.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <mosaic/graphics/ScenePath.h>

namespace mosaic::graphics {

struct ColorRGBA {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;
};

struct SceneRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

enum class SceneNodeType : uint8_t {
    Container,
    Label,
    Button,
    Image,
};

// A recorded vector shape painted in node-local coordinates. Shapes use the
// node's bounds origin as their origin so guest view drawing stays independent
// of the node's placement in the parent scene.
struct SceneShape {
    ScenePath path;
    SceneAffineTransform transform{};
    bool fillEnabled = true;
    ColorRGBA fillColor{0, 0, 0, 255};
    bool strokeEnabled = false;
    ColorRGBA strokeColor{0, 0, 0, 255};
    double strokeWidth = 1.0;
    bool evenOdd = false;
    // Optional text payload drawn after the path using fillColor. The text
    // layout origin (top-left) is transformed by `transform`, so guest
    // drawing calls keep exact z-order with vector shapes in the same list.
    std::string text;
    double fontSize = 13.0;
    std::string fontFamily;
    int fontWeight = 400;
    // Optional axis-aligned clip in node-local coordinates (the same space
    // produced by `transform`). Empty/zero-sized clips hide the shape.
    bool hasClipRect = false;
    SceneRect clipRect{};
};

struct SceneNode {
    SceneNodeType type = SceneNodeType::Container;
    SceneRect frame{};
    ColorRGBA background{0, 0, 0, 0};
    ColorRGBA border{0, 0, 0, 0};
    ColorRGBA textColor{28, 28, 30, 255};
    double cornerRadius = 0.0;
    double borderWidth = 0.0;
    double opacity = 1.0;
    bool hidden = false;
    bool clipsToBounds = false;
    // 0 = left, 1 = right, 2 = center (matches NS{Para,}TextAlignment and
    // NSTextAlignment on Darwin).
    int textAlignment = 0;
    double fontSize = 13.0;
    // Empty selects the platform UI font (Segoe UI on Windows).
    std::string fontFamily;
    int fontWeight = 400;
    std::string text;
    uint64_t tag = 0;
    std::vector<uint8_t> imagePixels;  // RGBA8, row-major
    uint32_t imageWidth = 0;
    uint32_t imageHeight = 0;
    std::vector<SceneShape> shapes;
    std::vector<std::shared_ptr<SceneNode>> children;
};

using SceneNodePtr = std::shared_ptr<SceneNode>;

inline SceneNodePtr makeSceneNode(SceneNodeType type = SceneNodeType::Container) {
    auto node = std::make_shared<SceneNode>();
    node->type = type;
    if (type == SceneNodeType::Label) {
        node->fontSize = 13.0;
        node->textColor = {28, 28, 30, 255};
    } else if (type == SceneNodeType::Button) {
        node->fontSize = 13.0;
        node->background = {0, 122, 255, 255};
        node->textColor = {255, 255, 255, 255};
        node->cornerRadius = 6.0;
        node->textAlignment = 2;
    }
    return node;
}

}  // namespace mosaic::graphics
