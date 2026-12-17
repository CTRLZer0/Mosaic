// Mosaic - portable scene graph/compositor contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/graphics/SceneCompositor.h>
#include <mosaic/graphics/SceneGraph.h>
#include <mosaic/graphics/SoftwareSceneRenderer.h>
#include <mosaic/graphics/SoftwareSurface.h>

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}

void requirePixel(const mosaic::graphics::SoftwareSurface& surface,
                  uint32_t x, uint32_t y, uint8_t r, uint8_t g, uint8_t b,
                  std::string_view message) {
    uint8_t rgba[4]{};
    require(surface.readPixel(x, y, rgba), message);
    require(rgba[0] == r && rgba[1] == g && rgba[2] == b,
            message);
}

bool regionHasDifferentPixel(const mosaic::graphics::SoftwareSurface& surface,
                             uint32_t x0, uint32_t y0, uint32_t width,
                             uint32_t height, uint8_t r, uint8_t g, uint8_t b) {
    for (uint32_t y = y0; y < y0 + height; ++y) {
        for (uint32_t x = x0; x < x0 + width; ++x) {
            uint8_t rgba[4]{};
            if (!surface.readPixel(x, y, rgba)) continue;
            if (rgba[0] != r || rgba[1] != g || rgba[2] != b) return true;
        }
    }
    return false;
}

}  // namespace

int main() {
    namespace graphics = mosaic::graphics;

    graphics::SceneNode root;
    root.frame = {0.0, 0.0, 200.0, 120.0};
    root.background = {240, 242, 246, 255};

    auto panel = graphics::makeSceneNode(graphics::SceneNodeType::Container);
    panel->frame = {20.0, 15.0, 160.0, 90.0};
    panel->background = {255, 255, 255, 255};
    panel->cornerRadius = 10.0;
    panel->border = {180, 184, 192, 255};
    panel->borderWidth = 1.0;
    panel->clipsToBounds = true;
    root.children.push_back(panel);

    auto hidden = graphics::makeSceneNode(graphics::SceneNodeType::Container);
    hidden->frame = {0.0, 0.0, 50.0, 50.0};
    hidden->background = {255, 0, 0, 255};
    hidden->hidden = true;
    panel->children.push_back(hidden);

    auto label = graphics::makeSceneNode(graphics::SceneNodeType::Label);
    label->frame = {10.0, 8.0, 140.0, 18.0};
    label->text = "Hello";
    label->fontSize = 13.0;
    label->textColor = {20, 20, 20, 255};
    label->textAlignment = 2;
    panel->children.push_back(label);

    auto button = graphics::makeSceneNode(graphics::SceneNodeType::Button);
    button->frame = {30.0, 42.0, 100.0, 28.0};
    button->text = "OK";
    button->fontSize = 13.0;
    button->background = {0, 122, 255, 255};
    button->textColor = {255, 255, 255, 255};
    panel->children.push_back(button);

    auto image = graphics::makeSceneNode(graphics::SceneNodeType::Image);
    image->frame = {140.0, 42.0, 12.0, 12.0};
    image->imageWidth = 2;
    image->imageHeight = 2;
    image->imagePixels = {
        255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 0, 255,
    };
    panel->children.push_back(image);

    graphics::SoftwareSurface surface;
    require(surface.resize(200, 120), "software surface resizes");
    graphics::SceneRenderStats stats{};
    require(graphics::SoftwareSceneRenderer::render(
                root, surface, {255, 255, 255, 255}, &stats),
            "software scene renderer succeeds");
    require(stats.nodesRendered >= 4, "visible scene nodes are rendered");

    requirePixel(surface, 2, 2, 240, 242, 246,
                 "root background is rasterized");
    requirePixel(surface, 100, 45, 255, 255, 255,
                 "rounded panel interior is white");
    requirePixel(surface, 20, 15, 240, 242, 246,
                 "rounded panel corner is antialiased/clipped");
    require(regionHasDifferentPixel(surface, 30, 23, 140, 18, 255, 255, 255),
            "label text rasterizes non-white pixels");
    require(regionHasDifferentPixel(surface, 50, 57, 100, 20, 0, 122, 255),
            "button text rasterizes over button background");
    requirePixel(surface, 20, 15, 240, 242, 246,
                 "hidden child does not paint");
    // Image occupies panel-local (140..152, 42..54) => surface (160..172, 57..69).
    requirePixel(surface, 162, 59, 255, 0, 0,
                 "image nearest-neighbour pixels paint");
    requirePixel(surface, 170, 67, 255, 255, 0,
                 "image bottom-right pixel paints");
    requirePixel(surface, 194, 114, 240, 242, 246,
                 "outside panel remains root background");

    // Clipping contract: a child crossing the panel edge must not leak.
    auto overflowing = graphics::makeSceneNode(graphics::SceneNodeType::Container);
    overflowing->frame = {150.0, 0.0, 30.0, 30.0};
    overflowing->background = {255, 0, 255, 255};
    panel->children.push_back(overflowing);
    require(graphics::SoftwareSceneRenderer::render(root, surface),
            "re-render with oversized clipped child succeeds");
    requirePixel(surface, 175, 20, 255, 0, 255,
                 "clipped child paints inside panel");
    requirePixel(surface, 190, 20, 240, 242, 246,
                 "clipped child does not leak past panel");

    // SceneCompositor handle/hierarchy/render contract used by host shells.
    graphics::SceneCompositor compositor;
    const auto rootHandle = compositor.createNode(
        graphics::SceneNodeType::Container, {0.0, 0.0, 64.0, 64.0});
    const auto childHandle = compositor.createNode(
        graphics::SceneNodeType::Container, {8.0, 8.0, 16.0, 16.0});
    require(rootHandle != 0 && childHandle != 0,
            "compositor allocates opaque handles");
    require(compositor.setBackground(rootHandle, {10, 20, 30, 255}),
            "compositor sets root background");
    require(compositor.setBackground(childHandle, {200, 100, 50, 255}),
            "compositor sets child background");
    require(compositor.attach(rootHandle, childHandle),
            "compositor attaches child");
    require(compositor.attachedCount() == 1,
            "compositor counts attached views");
    require(compositor.parentOf(childHandle) == rootHandle,
            "compositor exposes parent relation");
    require(compositor.rootOf(childHandle) == rootHandle,
            "compositor resolves root handle");
    graphics::SceneRect frame{};
    require(compositor.frameOf(childHandle, frame) &&
                frame.width == 16.0 && frame.height == 16.0,
            "compositor exposes node frame");
    require(compositor.setCornerRadius(childHandle, 4.0) &&
                compositor.setBorder(childHandle, {0, 0, 0, 255}, 1.0) &&
                compositor.setText(childHandle, "scene") &&
                compositor.setTextColor(childHandle, {255, 255, 255, 255}) &&
                compositor.setTextAlignment(childHandle, 2) &&
                compositor.setFontSize(childHandle, 11.0) &&
                compositor.setFontFamily(childHandle, "Segoe UI") &&
                compositor.setFontWeight(childHandle, 600),
            "compositor updates scene node properties");
    graphics::SceneShape compositorShape;
    compositorShape.path.addRect(1.0, 1.0, 4.0, 4.0);
    require(compositor.addShape(childHandle, compositorShape) &&
                compositor.clearShapes(childHandle),
            "compositor records and clears vector shapes");

    graphics::SoftwareSurface composited;
    require(composited.resize(64, 64), "compositor surface resizes");
    require(compositor.render(rootHandle, composited, {255, 255, 255, 255}),
            "compositor renders root scene");
    requirePixel(composited, 2, 2, 10, 20, 30,
                 "compositor paints root background");
    requirePixel(composited, 10, 10, 200, 100, 50,
                 "compositor paints attached child");
    require(compositor.detach(childHandle) && compositor.attachedCount() == 0,
            "compositor detaches child");
    require(compositor.render(rootHandle, composited),
            "compositor re-renders after detach");
    requirePixel(composited, 10, 10, 10, 20, 30,
                 "detached child no longer paints");
    require(compositor.attach(rootHandle, childHandle),
            "compositor re-attaches child before subtree teardown");
    require(compositor.destroyNode(rootHandle),
            "compositor destroys root subtree");
    require(!compositor.contains(rootHandle) && !compositor.contains(childHandle),
            "destroyed subtree handles are removed");

    // Recorded vector shapes (the AppKit/CGContext bridge target) rasterize
    // with anti-aliased fill and stroke.
    graphics::SceneNode shapeRoot;
    shapeRoot.frame = {0.0, 0.0, 80.0, 80.0};
    shapeRoot.background = {255, 255, 255, 255};
    auto shapeNode = graphics::makeSceneNode(graphics::SceneNodeType::Container);
    shapeNode->frame = {10.0, 10.0, 60.0, 60.0};
    graphics::SceneShape triangle;
    triangle.path.moveTo(5.0, 50.0).lineTo(30.0, 5.0).lineTo(55.0, 50.0).close();
    triangle.fillEnabled = true;
    triangle.fillColor = {255, 0, 0, 255};
    triangle.strokeEnabled = true;
    triangle.strokeColor = {0, 0, 255, 255};
    triangle.strokeWidth = 4.0;
    shapeNode->shapes.push_back(triangle);
    shapeRoot.children.push_back(shapeNode);
    graphics::SoftwareSurface shapeSurface;
    require(shapeSurface.resize(80, 80), "shape surface resizes");
    require(graphics::SoftwareSceneRenderer::render(
                shapeRoot, shapeSurface, {255, 255, 255, 255}),
            "shape scene renders");
    requirePixel(shapeSurface, 40, 40, 255, 0, 0,
                 "filled triangle interior paints");
    requirePixel(shapeSurface, 2, 2, 255, 255, 255,
                 "shape does not paint outside its path");
    require(regionHasDifferentPixel(shapeSurface, 15, 12, 50, 50, 255, 0, 0),
            "stroked outline paints outside the fill color");

    // Text payloads recorded through SceneGraphicsContext keep z-order with
    // vector shapes and honor the shape transform (translation + scale).
    graphics::SceneNode textShapeRoot;
    textShapeRoot.frame = {0.0, 0.0, 160.0, 80.0};
    textShapeRoot.background = {255, 255, 255, 255};
    auto textShapeNode =
        graphics::makeSceneNode(graphics::SceneNodeType::Container);
    textShapeNode->frame = {0.0, 0.0, 160.0, 80.0};
    graphics::SceneShape textShape;
    textShape.text = "Ag";
    textShape.fontSize = 18.0;
    textShape.fillColor = {0, 120, 0, 255};
    textShape.transform = {2.0, 0.0, 0.0, 2.0, 12.0, 10.0};
    textShapeNode->shapes.push_back(textShape);
    textShapeRoot.children.push_back(textShapeNode);
    graphics::SoftwareSurface textShapeSurface;
    require(textShapeSurface.resize(160, 80), "shape text surface resizes");
    require(graphics::SoftwareSceneRenderer::render(
                textShapeRoot, textShapeSurface, {255, 255, 255, 255}),
            "shape text scene renders");
    require(regionHasDifferentPixel(textShapeSurface, 12, 10, 120, 50, 255,
                                    255, 255),
            "transformed scene text paints glyph coverage");
    requirePixel(textShapeSurface, 2, 2, 255, 255, 255,
                 "transformed scene text stays inside its transformed bounds");

    // Axis-aligned clip rectangles recorded by SceneGraphicsContext restrict
    // shape painting without disturbing the node's own bounds.
    graphics::SceneNode clipRoot;
    clipRoot.frame = {0.0, 0.0, 60.0, 60.0};
    clipRoot.background = {255, 255, 255, 255};
    auto clipNode = graphics::makeSceneNode(graphics::SceneNodeType::Container);
    clipNode->frame = {10.0, 10.0, 40.0, 40.0};
    graphics::SceneShape clippedShape;
    clippedShape.path.addRect(0.0, 0.0, 40.0, 40.0);
    clippedShape.fillColor = {255, 0, 0, 255};
    clippedShape.hasClipRect = true;
    clippedShape.clipRect = {0.0, 0.0, 15.0, 15.0};
    clipNode->shapes.push_back(clippedShape);
    clipRoot.children.push_back(clipNode);
    graphics::SoftwareSurface clipSurface;
    require(clipSurface.resize(60, 60), "clip surface resizes");
    require(graphics::SoftwareSceneRenderer::render(
                clipRoot, clipSurface, {255, 255, 255, 255}),
            "clipped shape scene renders");
    requirePixel(clipSurface, 12, 12, 255, 0, 0,
                 "clipped shape paints inside its clip rectangle");
    requirePixel(clipSurface, 30, 30, 255, 255, 255,
                 "clipped shape does not paint outside its clip rectangle");

    // Hit testing used by platform shells to route input to tagged nodes.
    graphics::SceneCompositor hitCompositor;
    const auto hitRoot = hitCompositor.createNode(
        graphics::SceneNodeType::Container, {0.0, 0.0, 200.0, 120.0});
    const auto hitCard = hitCompositor.createNode(
        graphics::SceneNodeType::Container, {20.0, 10.0, 160.0, 100.0});
    const auto hitButton = hitCompositor.createNode(
        graphics::SceneNodeType::Button, {40.0, 50.0, 80.0, 24.0});
    require(hitCompositor.setTag(hitButton, 0x4242) &&
                hitCompositor.attach(hitRoot, hitCard) &&
                hitCompositor.attach(hitCard, hitButton),
            "hit-test scene nodes attach");
    uint64_t hitTag = 0;
    require(hitCompositor.hitTest(hitRoot, 60.0, 60.0, hitTag) &&
                hitTag == 0x4242,
            "hit test resolves nested tagged button");
    require(!hitCompositor.hitTest(hitRoot, 5.0, 5.0, hitTag),
            "hit test ignores untagged background");
    require(hitCompositor.setHidden(hitButton, true) &&
                !hitCompositor.hitTest(hitRoot, 60.0, 60.0, hitTag),
            "hidden node is not hit-testable");

    const uint32_t textWidth13 =
        graphics::SoftwareSceneRenderer::measureTextWidth("Hello", 13.0);
    const uint32_t textWidth26 =
        graphics::SoftwareSceneRenderer::measureTextWidth("Hello", 26.0);
    require(textWidth13 > 0 && textWidth26 > textWidth13 &&
                graphics::SoftwareSceneRenderer::textLineHeight(13.0) > 0 &&
                graphics::SoftwareSceneRenderer::textLineHeight(26.0) >
                    graphics::SoftwareSceneRenderer::textLineHeight(13.0),
            "software text metrics scale with font size");
#if defined(_WIN32)
    // Windows uses DirectWrite; verify hinted grayscale glyph coverage instead
    // of silently falling back to the bi-level bitmap font.
    graphics::SceneNode antiAliasRoot;
    antiAliasRoot.frame = {0.0, 0.0, 160.0, 64.0};
    antiAliasRoot.background = {255, 255, 255, 255};
    auto antiAliasLabel =
        graphics::makeSceneNode(graphics::SceneNodeType::Label);
    antiAliasLabel->frame = {8.0, 8.0, 144.0, 40.0};
    antiAliasLabel->text = "Abg";
    antiAliasLabel->fontSize = 28.0;
    antiAliasLabel->textColor = {0, 0, 0, 255};
    antiAliasRoot.children.push_back(antiAliasLabel);
    graphics::SoftwareSurface antiAliasSurface;
    require(antiAliasSurface.resize(160, 64), "anti-alias surface resizes");
    require(graphics::SoftwareSceneRenderer::render(
                antiAliasRoot, antiAliasSurface, {255, 255, 255, 255}),
            "anti-alias scene renders");
    bool seen[256]{};
    uint32_t distinctLevels = 0;
    for (uint32_t y = 8; y < 48; ++y) {
        for (uint32_t x = 8; x < 152; ++x) {
            uint8_t rgba[4]{};
            if (!antiAliasSurface.readPixel(x, y, rgba)) continue;
            if (rgba[0] != 255 && !seen[rgba[0]]) {
                seen[rgba[0]] = true;
                ++distinctLevels;
            }
        }
    }
    require(distinctLevels >= 3,
            "DirectWrite text produces anti-aliased coverage levels");
#endif
    return 0;
}
