/*
 * Mosaic - stateful scene graphics context shared by AppKit/CoreGraphics.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/appkit/SceneGraphicsContext.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "PlatformWindowPresenter.h"

namespace mosaic::appkit {
namespace {

constexpr uint64_t kFirstContextHandle = 0x5347435800000001ULL;
constexpr uint64_t kFirstPathHandle = 0x5347504800000001ULL;
constexpr uint64_t kFirstColorHandle = 0x5347434C00000001ULL;

struct GraphicsState {
    double fill[4] = {0.0, 0.0, 0.0, 1.0};
    double stroke[4] = {0.0, 0.0, 0.0, 1.0};
    double lineWidth = 1.0;
    double alpha = 1.0;
    graphics::SceneAffineTransform transform{};
    bool hasClipRect = false;
    double clipX = 0.0;
    double clipY = 0.0;
    double clipWidth = 0.0;
    double clipHeight = 0.0;
};

struct Context {
    GraphicsState state;
    std::vector<GraphicsState> savedStates;
    graphics::ScenePath path;
    void* targetView = nullptr;
};

struct Registry {
    std::mutex mutex;
    std::unordered_map<SceneGraphicsContext, std::shared_ptr<Context>> contexts;
    std::unordered_map<SceneGraphicsPath, std::shared_ptr<graphics::ScenePath>>
        paths;
    std::unordered_map<SceneGraphicsColor, std::array<double, 4>> colors;
    uint64_t nextContext = kFirstContextHandle;
    uint64_t nextPath = kFirstPathHandle;
    uint64_t nextColor = kFirstColorHandle;
};

Registry& registry() {
    static auto* value = new Registry;
    return *value;
}

thread_local SceneGraphicsContext gCurrentSceneGraphicsContext = 0;

std::shared_ptr<Context> contextFor(SceneGraphicsContext handle) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.contexts.find(handle);
    return found == state.contexts.end() ? nullptr : found->second;
}

std::shared_ptr<graphics::ScenePath> pathFor(SceneGraphicsPath handle) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.paths.find(handle);
    return found == state.paths.end() ? nullptr : found->second;
}

uint8_t colorByte(double value) {
    if (!std::isfinite(value)) return 0;
    return static_cast<uint8_t>(
        std::lround(std::clamp(value, 0.0, 1.0) * 255.0));
}

graphics::ColorRGBA toColor(const double components[4], double globalAlpha) {
    const double alpha =
        std::clamp(components[3], 0.0, 1.0) * std::clamp(globalAlpha, 0.0, 1.0);
    return {colorByte(components[0]), colorByte(components[1]),
            colorByte(components[2]), colorByte(alpha)};
}

void submitShape(const std::shared_ptr<Context>& context,
                 const graphics::ScenePath& path, bool fill, bool stroke,
                 const double fillColor[4], const double strokeColor[4],
                 double lineWidth, bool evenOdd) {
    if (context == nullptr || context->targetView == nullptr ||
        path.empty()) {
        return;
    }
    graphics::SceneShape shape;
    shape.path = path;
    shape.transform = context->state.transform;
    shape.fillEnabled = fill;
    shape.fillColor = toColor(fillColor, context->state.alpha);
    shape.strokeEnabled = stroke;
    shape.strokeColor = toColor(strokeColor, context->state.alpha);
    shape.strokeWidth = std::max(0.0, lineWidth);
    shape.evenOdd = evenOdd;
    if (context->state.hasClipRect) {
        shape.hasClipRect = true;
        shape.clipRect = {context->state.clipX, context->state.clipY,
                          context->state.clipWidth, context->state.clipHeight};
    }
    detail::platformWindowPresenter().appendShape(context->targetView, shape);
}

graphics::SceneAffineTransform multiply(const graphics::SceneAffineTransform& l,
                                        const graphics::SceneAffineTransform& r) {
    // CoreGraphics concatenation: new transform = l * r (r applied first).
    graphics::SceneAffineTransform out;
    out.a = l.a * r.a + l.c * r.b;
    out.b = l.b * r.a + l.d * r.b;
    out.c = l.a * r.c + l.c * r.d;
    out.d = l.b * r.c + l.d * r.d;
    out.tx = l.a * r.tx + l.c * r.ty + l.tx;
    out.ty = l.b * r.tx + l.d * r.ty + l.ty;
    return out;
}

}  // namespace

SceneGraphicsColor createSceneGraphicsColor(double red, double green,
                                            double blue, double alpha) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const SceneGraphicsColor handle = state.nextColor++;
    state.colors.emplace(handle, std::array<double, 4>{red, green, blue, alpha});
    return handle;
}

void retainSceneGraphicsColor(SceneGraphicsColor) {}
void releaseSceneGraphicsColor(SceneGraphicsColor) {}

bool getSceneGraphicsColorComponents(SceneGraphicsColor handle,
                                     double components[4]) {
    if (components == nullptr) return false;
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.colors.find(handle);
    if (found == state.colors.end()) return false;
    for (size_t index = 0; index < 4; ++index) {
        components[index] = found->second[index];
    }
    return true;
}

SceneGraphicsContext createSceneGraphicsContext() {
    auto context = std::make_shared<Context>();
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const SceneGraphicsContext handle = state.nextContext++;
    state.contexts.emplace(handle, std::move(context));
    return handle;
}

void retainSceneGraphicsContext(SceneGraphicsContext context) {
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.contexts.find(context);
    if (found == state.contexts.end()) return;
    // Contexts are owned by shared_ptr; retaining an already-live handle is a
    // no-op. AppKit/guest pairs balance retain/release around active draws.
    (void)found;
}

void releaseSceneGraphicsContext(SceneGraphicsContext context) {
    if (context == kInvalidSceneGraphicsContext) return;
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.contexts.find(context);
    if (found == state.contexts.end()) return;
    if (found->second.use_count() <= 1) state.contexts.erase(found);
}

bool sceneGraphicsContextExists(SceneGraphicsContext context) {
    return contextFor(context) != nullptr;
}

void setCurrentSceneGraphicsContext(SceneGraphicsContext context) {
    gCurrentSceneGraphicsContext = context;
}

SceneGraphicsContext currentSceneGraphicsContext() {
    return gCurrentSceneGraphicsContext;
}

void setSceneGraphicsContextTarget(SceneGraphicsContext contextHandle,
                                   void* platformView, double viewHeight,
                                   bool viewIsFlipped) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->targetView = platformView;
    graphics::SceneAffineTransform transform;
    if (!viewIsFlipped && viewHeight > 0.0) {
        // AppKit's default non-flipped view coordinate system has its origin at
        // the bottom-left; the scene graph uses top-left.
        transform.d = -1.0;
        transform.ty = viewHeight;
    }
    context->state.transform = transform;
}

void saveSceneGraphicsState(SceneGraphicsContext contextHandle) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    if (context->savedStates.size() < 1024) {
        context->savedStates.push_back(context->state);
    }
}

void restoreSceneGraphicsState(SceneGraphicsContext contextHandle) {
    auto context = contextFor(contextHandle);
    if (context == nullptr || context->savedStates.empty()) return;
    context->state = context->savedStates.back();
    context->savedStates.pop_back();
}

void setSceneGraphicsFillColor(SceneGraphicsContext contextHandle,
                               double red, double green, double blue,
                               double alpha) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->state.fill[0] = red;
    context->state.fill[1] = green;
    context->state.fill[2] = blue;
    context->state.fill[3] = alpha;
}

void setSceneGraphicsStrokeColor(SceneGraphicsContext contextHandle,
                                 double red, double green, double blue,
                                 double alpha) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->state.stroke[0] = red;
    context->state.stroke[1] = green;
    context->state.stroke[2] = blue;
    context->state.stroke[3] = alpha;
}

void setSceneGraphicsLineWidth(SceneGraphicsContext contextHandle,
                               double width) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->state.lineWidth = std::max(0.0, width);
}

void setSceneGraphicsAlpha(SceneGraphicsContext contextHandle, double alpha) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->state.alpha = std::clamp(alpha, 0.0, 1.0);
}

void clipSceneGraphicsRect(SceneGraphicsContext contextHandle, double x,
                           double y, double width, double height) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    const auto& transform = context->state.transform;
    const auto transformX = [&](double px, double py) {
        return transform.a * px + transform.c * py + transform.tx;
    };
    const auto transformY = [&](double px, double py) {
        return transform.b * px + transform.d * py + transform.ty;
    };
    const double cornersX[4] = {transformX(x, y),
                                transformX(x + width, y),
                                transformX(x + width, y + height),
                                transformX(x, y + height)};
    const double cornersY[4] = {transformY(x, y),
                                transformY(x + width, y),
                                transformY(x + width, y + height),
                                transformY(x, y + height)};
    double minX = cornersX[0];
    double maxX = cornersX[0];
    double minY = cornersY[0];
    double maxY = cornersY[0];
    for (size_t index = 1; index < 4; ++index) {
        minX = std::min(minX, cornersX[index]);
        maxX = std::max(maxX, cornersX[index]);
        minY = std::min(minY, cornersY[index]);
        maxY = std::max(maxY, cornersY[index]);
    }
    if (!std::isfinite(minX) || !std::isfinite(minY) ||
        !std::isfinite(maxX) || !std::isfinite(maxY)) {
        return;
    }
    if (!(maxX > minX) || !(maxY > minY)) {
        context->state.hasClipRect = true;
        context->state.clipX = 0.0;
        context->state.clipY = 0.0;
        context->state.clipWidth = 0.0;
        context->state.clipHeight = 0.0;
        return;
    }
    if (context->state.hasClipRect) {
        minX = std::max(minX, context->state.clipX);
        minY = std::max(minY, context->state.clipY);
        maxX = std::min(maxX, context->state.clipX + context->state.clipWidth);
        maxY = std::min(maxY, context->state.clipY + context->state.clipHeight);
        if (!(maxX > minX) || !(maxY > minY)) {
            maxX = minX;
            maxY = minY;
        }
    }
    context->state.hasClipRect = true;
    context->state.clipX = minX;
    context->state.clipY = minY;
    context->state.clipWidth = std::max(0.0, maxX - minX);
    context->state.clipHeight = std::max(0.0, maxY - minY);
}

void resetSceneGraphicsClip(SceneGraphicsContext contextHandle) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->state.hasClipRect = false;
    context->state.clipX = 0.0;
    context->state.clipY = 0.0;
    context->state.clipWidth = 0.0;
    context->state.clipHeight = 0.0;
}

bool getSceneGraphicsClipRect(SceneGraphicsContext contextHandle,
                              double rect[4]) {
    auto context = contextFor(contextHandle);
    if (context == nullptr || !context->state.hasClipRect) return false;
    if (rect != nullptr) {
        rect[0] = context->state.clipX;
        rect[1] = context->state.clipY;
        rect[2] = context->state.clipWidth;
        rect[3] = context->state.clipHeight;
    }
    return true;
}

void setSceneGraphicsTransform(SceneGraphicsContext contextHandle, double a,
                               double b, double c, double d, double tx,
                               double ty) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->state.transform = {a, b, c, d, tx, ty};
}

void concatenateSceneGraphicsTransform(SceneGraphicsContext contextHandle,
                                       double a, double b, double c, double d,
                                       double tx, double ty) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    const graphics::SceneAffineTransform composed{
        a, b, c, d, tx, ty};
    context->state.transform =
        multiply(context->state.transform, composed);
}

void getSceneGraphicsTransform(SceneGraphicsContext contextHandle, double& a,
                               double& b, double& c, double& d, double& tx,
                               double& ty) {
    a = 1.0;
    b = 0.0;
    c = 0.0;
    d = 1.0;
    tx = 0.0;
    ty = 0.0;
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    a = context->state.transform.a;
    b = context->state.transform.b;
    c = context->state.transform.c;
    d = context->state.transform.d;
    tx = context->state.transform.tx;
    ty = context->state.transform.ty;
}

void translateSceneGraphics(SceneGraphicsContext contextHandle, double tx,
                            double ty) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    const graphics::SceneAffineTransform translation{1.0, 0.0, 0.0, 1.0, tx, ty};
    context->state.transform =
        multiply(context->state.transform, translation);
}

void scaleSceneGraphics(SceneGraphicsContext contextHandle, double sx,
                        double sy) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    const graphics::SceneAffineTransform scaling{sx, 0.0, 0.0, sy, 0.0, 0.0};
    context->state.transform =
        multiply(context->state.transform, scaling);
}

void rotateSceneGraphics(SceneGraphicsContext contextHandle, double radians) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    const double cosine = std::cos(radians);
    const double sine = std::sin(radians);
    const graphics::SceneAffineTransform rotation{
        cosine, sine, -sine, cosine, 0.0, 0.0};
    context->state.transform =
        multiply(context->state.transform, rotation);
}

void beginSceneGraphicsPath(SceneGraphicsContext contextHandle) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->path.commands.clear();
}

void moveSceneGraphicsPathTo(SceneGraphicsContext contextHandle, double x,
                             double y) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->path.moveTo(x, y);
}

void addSceneGraphicsLineTo(SceneGraphicsContext contextHandle, double x,
                            double y) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->path.lineTo(x, y);
}

void addSceneGraphicsQuadTo(SceneGraphicsContext contextHandle,
                            double controlX, double controlY, double x,
                            double y) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->path.quadTo(controlX, controlY, x, y);
}

void addSceneGraphicsCurveTo(SceneGraphicsContext contextHandle,
                             double control1X, double control1Y,
                             double control2X, double control2Y, double x,
                             double y) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->path.cubicTo(control1X, control1Y, control2X, control2Y, x, y);
}

void addSceneGraphicsRect(SceneGraphicsContext contextHandle, double x,
                          double y, double width, double height) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->path.addRect(x, y, width, height);
}

void addSceneGraphicsEllipse(SceneGraphicsContext contextHandle, double x,
                             double y, double width, double height) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->path.addEllipse(x, y, width, height);
}

void addSceneGraphicsPath(SceneGraphicsContext contextHandle,
                          const graphics::ScenePath& path) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->path.commands.insert(context->path.commands.end(),
                                  path.commands.begin(), path.commands.end());
}

void addSceneGraphicsPathRef(SceneGraphicsContext contextHandle,
                             SceneGraphicsPath pathHandle) {
    const auto path = pathFor(pathHandle);
    if (path == nullptr) return;
    addSceneGraphicsPath(contextHandle, *path);
}

void closeSceneGraphicsPath(SceneGraphicsContext contextHandle) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    context->path.close();
}

void clearSceneGraphicsPath(SceneGraphicsContext contextHandle) {
    beginSceneGraphicsPath(contextHandle);
}

graphics::ScenePath copySceneGraphicsPath(SceneGraphicsContext contextHandle) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return {};
    return context->path;
}

void fillSceneGraphicsPath(SceneGraphicsContext contextHandle, bool evenOdd) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    submitShape(context, context->path, true, false, context->state.fill,
                context->state.stroke, context->state.lineWidth, evenOdd);
    context->path.commands.clear();
}

void strokeSceneGraphicsPath(SceneGraphicsContext contextHandle) {
    auto context = contextFor(contextHandle);
    if (context == nullptr) return;
    submitShape(context, context->path, false, true, context->state.fill,
                context->state.stroke, context->state.lineWidth, false);
    context->path.commands.clear();
}

void fillSceneGraphicsRect(SceneGraphicsContext contextHandle, double x,
                           double y, double width, double height) {
    auto context = contextFor(contextHandle);
    if (context == nullptr || width <= 0.0 || height <= 0.0) return;
    graphics::ScenePath path;
    path.addRect(x, y, width, height);
    submitShape(context, path, true, false, context->state.fill,
                context->state.stroke, context->state.lineWidth, false);
}

void strokeSceneGraphicsRect(SceneGraphicsContext contextHandle, double x,
                             double y, double width, double height) {
    auto context = contextFor(contextHandle);
    if (context == nullptr || width <= 0.0 || height <= 0.0) return;
    graphics::ScenePath path;
    path.addRect(x, y, width, height);
    submitShape(context, path, false, true, context->state.fill,
                context->state.stroke, context->state.lineWidth, false);
}

void drawSceneGraphicsText(SceneGraphicsContext contextHandle,
                           std::string_view utf8, double x, double y,
                           double fontSize, double red, double green,
                           double blue, double alpha,
                           std::string_view fontFamily, int fontWeight) {
    auto context = contextFor(contextHandle);
    if (context == nullptr || context->targetView == nullptr || utf8.empty()) {
        return;
    }
    if (!std::isfinite(fontSize) || fontSize <= 0.0) fontSize = 13.0;
    graphics::SceneShape shape;
    shape.text.assign(utf8);
    shape.fontSize = fontSize;
    shape.fontFamily.assign(fontFamily);
    shape.fontWeight = fontWeight;
    const double components[4] = {red, green, blue, alpha};
    shape.fillColor = toColor(components, context->state.alpha);
    shape.fillEnabled = true;
    const graphics::SceneAffineTransform translation{1.0, 0.0, 0.0, 1.0,
                                                     x, y};
    shape.transform = multiply(context->state.transform, translation);
    if (context->state.hasClipRect) {
        shape.hasClipRect = true;
        shape.clipRect = {context->state.clipX, context->state.clipY,
                          context->state.clipWidth, context->state.clipHeight};
    }
    detail::platformWindowPresenter().appendShape(context->targetView, shape);
}

void fillSceneGraphicsEllipse(SceneGraphicsContext contextHandle, double x,
                              double y, double width, double height) {
    auto context = contextFor(contextHandle);
    if (context == nullptr || width <= 0.0 || height <= 0.0) return;
    graphics::ScenePath path;
    path.addEllipse(x, y, width, height);
    submitShape(context, path, true, false, context->state.fill,
                context->state.stroke, context->state.lineWidth, false);
}

void strokeSceneGraphicsEllipse(SceneGraphicsContext contextHandle, double x,
                                double y, double width, double height) {
    auto context = contextFor(contextHandle);
    if (context == nullptr || width <= 0.0 || height <= 0.0) return;
    graphics::ScenePath path;
    path.addEllipse(x, y, width, height);
    submitShape(context, path, false, true, context->state.fill,
                context->state.stroke, context->state.lineWidth, false);
}

SceneGraphicsPath createSceneGraphicsPath() {
    auto path = std::make_shared<graphics::ScenePath>();
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const SceneGraphicsPath handle = state.nextPath++;
    state.paths.emplace(handle, std::move(path));
    return handle;
}

void retainSceneGraphicsPath(SceneGraphicsPath) {}

void releaseSceneGraphicsPath(SceneGraphicsPath handle) {
    if (handle == kInvalidSceneGraphicsPath) return;
    auto& state = registry();
    std::lock_guard lock(state.mutex);
    const auto found = state.paths.find(handle);
    if (found == state.paths.end()) return;
    if (found->second.use_count() <= 1) state.paths.erase(found);
}

bool sceneGraphicsPathExists(SceneGraphicsPath handle) {
    return pathFor(handle) != nullptr;
}

void scenePathMoveTo(SceneGraphicsPath handle, double x, double y) {
    if (auto path = pathFor(handle)) path->moveTo(x, y);
}

void scenePathAddLineTo(SceneGraphicsPath handle, double x, double y) {
    if (auto path = pathFor(handle)) path->lineTo(x, y);
}

void scenePathAddQuadTo(SceneGraphicsPath handle, double controlX,
                                double controlY, double x, double y) {
    if (auto path = pathFor(handle)) path->quadTo(controlX, controlY, x, y);
}

void scenePathAddCurveTo(SceneGraphicsPath handle, double control1X,
                                 double control1Y, double control2X,
                                 double control2Y, double x, double y) {
    if (auto path = pathFor(handle)) {
        path->cubicTo(control1X, control1Y, control2X, control2Y, x, y);
    }
}

void scenePathAddRect(SceneGraphicsPath handle, double x, double y,
                              double width, double height) {
    if (auto path = pathFor(handle)) path->addRect(x, y, width, height);
}

void scenePathAddEllipse(SceneGraphicsPath handle, double x, double y,
                                 double width, double height) {
    if (auto path = pathFor(handle)) path->addEllipse(x, y, width, height);
}

void scenePathClose(SceneGraphicsPath handle) {
    if (auto path = pathFor(handle)) path->close();
}

bool scenePathCopy(SceneGraphicsPath handle,
                              graphics::ScenePath& out) {
    const auto path = pathFor(handle);
    if (path == nullptr) return false;
    out = *path;
    return true;
}

bool sceneGraphicsPathIsEmpty(SceneGraphicsPath handle) {
    const auto path = pathFor(handle);
    return path == nullptr || path->empty();
}

void appendSceneGraphicsPathRef(SceneGraphicsPath destination,
                                SceneGraphicsPath source) {
    auto target = pathFor(destination);
    const auto from = pathFor(source);
    if (target == nullptr || from == nullptr) return;
    target->commands.insert(target->commands.end(), from->commands.begin(),
                            from->commands.end());
}

void assignSceneGraphicsPath(SceneGraphicsPath destination,
                             const graphics::ScenePath& path) {
    auto target = pathFor(destination);
    if (target == nullptr) return;
    *target = path;
}

}  // namespace mosaic::appkit
