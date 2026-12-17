/*
 * Mosaic - deterministic CPU renderer for the retained scene graph.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/SoftwareSceneRenderer.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "SceneTextRasterizer.h"

namespace mosaic::graphics {
namespace {

struct RectD {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

RectD intersectRect(const RectD& a, const RectD& b) {
    const double x0 = (std::max)(a.x, b.x);
    const double y0 = (std::max)(a.y, b.y);
    const double x1 = (std::min)(a.x + a.width, b.x + b.width);
    const double y1 = (std::min)(a.y + a.height, b.y + b.height);
    return {x0, y0, (std::max)(0.0, x1 - x0), (std::max)(0.0, y1 - y0)};
}

double clamp01(double value) {
    if (!(value > 0.0)) return 0.0;
    if (value > 1.0) return 1.0;
    return value;
}

void blendPixel(SoftwareSurface& surface, int x, int y,
                double red, double green, double blue, double alpha) {
    if (alpha <= 0.0) return;
    if (x < 0 || y < 0 ||
        static_cast<uint32_t>(x) >= surface.width() ||
        static_cast<uint32_t>(y) >= surface.height()) {
        return;
    }
    const double a = clamp01(alpha);
    if (a <= 0.0) return;
    const size_t rowBytes = surface.rowBytes();
    auto bytes = surface.bytes();
    const size_t offset = static_cast<size_t>(y) * rowBytes +
                          static_cast<size_t>(x) * SoftwareSurface::kBytesPerPixel;
    if (offset + 3 >= bytes.size()) return;
    const double dstR = bytes[offset + 0];
    const double dstG = bytes[offset + 1];
    const double dstB = bytes[offset + 2];
    const double dstA = bytes[offset + 3] / 255.0;
    const double inverseSource = 1.0 - a;
    const double dstWeight = dstA * inverseSource;
    const double outA = a + dstWeight;
    if (outA <= 1e-9) {
        bytes[offset + 0] = 0;
        bytes[offset + 1] = 0;
        bytes[offset + 2] = 0;
        bytes[offset + 3] = 0;
        return;
    }
    const auto toByte = [](double value) -> uint8_t {
        if (!(value > 0.0)) return 0;
        if (value >= 255.0) return 255;
        return static_cast<uint8_t>(std::lround(value));
    };
    bytes[offset + 0] = toByte((red * a + dstR * dstWeight) / outA);
    bytes[offset + 1] = toByte((green * a + dstG * dstWeight) / outA);
    bytes[offset + 2] = toByte((blue * a + dstB * dstWeight) / outA);
    bytes[offset + 3] = toByte(outA * 255.0);
}

void fillAxisRect(SoftwareSurface& surface, const RectD& rect,
                  const ColorRGBA& color, double opacity, const RectD& clip) {
    if (rect.width <= 0.0 || rect.height <= 0.0) return;
    const double alpha = (color.a / 255.0) * clamp01(opacity);
    if (alpha <= 0.0) return;
    RectD visible = intersectRect(rect, clip);
    if (visible.width <= 0.0 || visible.height <= 0.0) return;
    const double x0 = visible.x;
    const double y0 = visible.y;
    const double x1 = visible.x + visible.width;
    const double y1 = visible.y + visible.height;
    const int minX = (std::max)(0, static_cast<int>(std::floor(x0)));
    const int minY = (std::max)(0, static_cast<int>(std::floor(y0)));
    const int maxX = (std::min)(static_cast<int>(surface.width()) - 1,
                                static_cast<int>(std::ceil(x1)) - 1);
    const int maxY = (std::min)(static_cast<int>(surface.height()) - 1,
                                static_cast<int>(std::ceil(y1)) - 1);
    for (int y = minY; y <= maxY; ++y) {
        const double py0 = static_cast<double>(y);
        const double py1 = py0 + 1.0;
        const double coverY = (std::min)(py1, y1) - (std::max)(py0, y0);
        if (coverY <= 0.0) continue;
        for (int x = minX; x <= maxX; ++x) {
            const double px0 = static_cast<double>(x);
            const double px1 = px0 + 1.0;
            const double coverX = (std::min)(px1, x1) - (std::max)(px0, x0);
            if (coverX <= 0.0) continue;
            blendPixel(surface, x, y, color.r, color.g, color.b,
                       alpha * coverX * coverY);
        }
    }
}

double roundedRectDistance(double px, double py, const RectD& rect, double radius) {
    const double cx = rect.x + rect.width * 0.5;
    const double cy = rect.y + rect.height * 0.5;
    const double qx = std::abs(px - cx) - (rect.width * 0.5 - radius);
    const double qy = std::abs(py - cy) - (rect.height * 0.5 - radius);
    const double outside = std::hypot((std::max)(qx, 0.0), (std::max)(qy, 0.0));
    const double inside = (std::min)((std::max)(qx, qy), 0.0);
    return outside + inside - radius;
}

void fillRoundedRect(SoftwareSurface& surface, const RectD& rect,
                     double radius, const ColorRGBA& color, double opacity,
                     const RectD& clip) {
    if (rect.width <= 0.0 || rect.height <= 0.0) return;
    const double clampedRadius = (std::max)(
        0.0, (std::min)(radius, (std::min)(rect.width, rect.height) * 0.5));
    if (clampedRadius <= 0.01) {
        fillAxisRect(surface, rect, color, opacity, clip);
        return;
    }
    const double alpha = (color.a / 255.0) * clamp01(opacity);
    if (alpha <= 0.0) return;
    RectD bounds = intersectRect(
        {rect.x - 1.0, rect.y - 1.0, rect.width + 2.0, rect.height + 2.0},
        clip);
    if (bounds.width <= 0.0 || bounds.height <= 0.0) return;
    const int minX = (std::max)(0, static_cast<int>(std::floor(bounds.x)));
    const int minY = (std::max)(0, static_cast<int>(std::floor(bounds.y)));
    const int maxX = (std::min)(static_cast<int>(surface.width()) - 1,
                                static_cast<int>(std::ceil(bounds.x + bounds.width)) - 1);
    const int maxY = (std::min)(static_cast<int>(surface.height()) - 1,
                                static_cast<int>(std::ceil(bounds.y + bounds.height)) - 1);
    for (int y = minY; y <= maxY; ++y) {
        const double py = static_cast<double>(y) + 0.5;
        for (int x = minX; x <= maxX; ++x) {
            const double px = static_cast<double>(x) + 0.5;
            const double distance = roundedRectDistance(px, py, rect, clampedRadius);
            const double coverage = clamp01(0.5 - distance);
            if (coverage > 0.0) {
                blendPixel(surface, x, y, color.r, color.g, color.b,
                           alpha * coverage);
            }
        }
    }
}

void strokeRoundedRect(SoftwareSurface& surface, const RectD& rect,
                       double radius, double borderWidth, const ColorRGBA& color,
                       double opacity, const RectD& clip) {
    if (rect.width <= 0.0 || rect.height <= 0.0 || borderWidth <= 0.0) return;
    const double bw = (std::min)(borderWidth,
                                 (std::min)(rect.width, rect.height) * 0.5);
    if (bw <= 0.0) return;
    const double clampedRadius = (std::max)(
        0.0, (std::min)(radius, (std::min)(rect.width, rect.height) * 0.5));
    const double alpha = (color.a / 255.0) * clamp01(opacity);
    if (alpha <= 0.0) return;
    RectD bounds = intersectRect(
        {rect.x - 1.0, rect.y - 1.0, rect.width + 2.0, rect.height + 2.0},
        clip);
    if (bounds.width <= 0.0 || bounds.height <= 0.0) return;
    const int minX = (std::max)(0, static_cast<int>(std::floor(bounds.x)));
    const int minY = (std::max)(0, static_cast<int>(std::floor(bounds.y)));
    const int maxX = (std::min)(static_cast<int>(surface.width()) - 1,
                                static_cast<int>(std::ceil(bounds.x + bounds.width)) - 1);
    const int maxY = (std::min)(static_cast<int>(surface.height()) - 1,
                                static_cast<int>(std::ceil(bounds.y + bounds.height)) - 1);
    for (int y = minY; y <= maxY; ++y) {
        const double py = static_cast<double>(y) + 0.5;
        for (int x = minX; x <= maxX; ++x) {
            const double px = static_cast<double>(x) + 0.5;
            const double distance = roundedRectDistance(px, py, rect, clampedRadius);
            const double coverage = clamp01(
                0.5 + bw * 0.5 - std::abs(distance + bw * 0.5));
            if (coverage > 0.0) {
                blendPixel(surface, x, y, color.r, color.g, color.b,
                           alpha * coverage);
            }
        }
    }
}

void blitImage(SoftwareSurface& surface, const RectD& rect,
               const SceneNode& node, double opacity, const RectD& clip) {
    if (node.imagePixels.empty() || node.imageWidth == 0 || node.imageHeight == 0 ||
        rect.width <= 0.0 || rect.height <= 0.0) {
        return;
    }
    const size_t expected = static_cast<size_t>(node.imageWidth) *
                            static_cast<size_t>(node.imageHeight) * 4U;
    if (node.imagePixels.size() < expected) return;
    RectD visible = intersectRect(rect, clip);
    if (visible.width <= 0.0 || visible.height <= 0.0) return;
    const int minX = (std::max)(0, static_cast<int>(std::floor(visible.x)));
    const int minY = (std::max)(0, static_cast<int>(std::floor(visible.y)));
    const int maxX = (std::min)(static_cast<int>(surface.width()) - 1,
                                static_cast<int>(std::ceil(visible.x + visible.width)) - 1);
    const int maxY = (std::min)(static_cast<int>(surface.height()) - 1,
                                static_cast<int>(std::ceil(visible.y + visible.height)) - 1);
    for (int y = minY; y <= maxY; ++y) {
        const double v = (static_cast<double>(y) + 0.5 - rect.y) / rect.height;
        int sy = static_cast<int>(std::floor(v * node.imageHeight));
        sy = (std::max)(0, (std::min)(sy, static_cast<int>(node.imageHeight) - 1));
        for (int x = minX; x <= maxX; ++x) {
            const double u = (static_cast<double>(x) + 0.5 - rect.x) / rect.width;
            int sx = static_cast<int>(std::floor(u * node.imageWidth));
            sx = (std::max)(0, (std::min)(sx, static_cast<int>(node.imageWidth) - 1));
            const size_t source = (static_cast<size_t>(sy) * node.imageWidth +
                                   static_cast<size_t>(sx)) * 4U;
            const double pixelAlpha = node.imagePixels[source + 3] / 255.0;
            blendPixel(surface, x, y,
                       node.imagePixels[source + 0],
                       node.imagePixels[source + 1],
                       node.imagePixels[source + 2],
                       pixelAlpha * clamp01(opacity));
        }
    }
}

void drawText(SoftwareSurface& surface, const RectD& rect,
              const SceneNode& node, double opacity, const RectD& clip) {
    if (node.text.empty()) return;
    if (rect.width <= 0.0 || rect.height <= 0.0) return;
    detail::RasterizedTextLine line;
    if (!detail::rasterizeTextLine(node.text, node.fontSize, line,
                                   node.fontFamily, node.fontWeight) ||
        line.width == 0 || line.height == 0 || line.alpha.empty()) {
        return;
    }
    const double padding = 2.0;
    double textX = rect.x + padding;
    if (node.textAlignment == 1) {
        textX = rect.x + rect.width - line.advance - padding;
    } else if (node.textAlignment == 2) {
        textX = rect.x + (rect.width - line.advance) * 0.5;
    }
    double textY = rect.y + (rect.height - line.lineHeight) * 0.5;
    if (textY < rect.y) textY = rect.y;
    const int originX =
        static_cast<int>(std::lround(textX)) + line.originX;
    const int originY =
        static_cast<int>(std::lround(textY)) + line.originY;
    const RectD textClip = intersectRect(rect, clip);
    if (textClip.width <= 0.0 || textClip.height <= 0.0) return;
    const double colorAlpha = (node.textColor.a / 255.0) * clamp01(opacity);
    if (colorAlpha <= 0.0) return;
    const int clipMinX = (std::max)(0, static_cast<int>(std::floor(textClip.x)));
    const int clipMinY = (std::max)(0, static_cast<int>(std::floor(textClip.y)));
    const int clipMaxX = (std::min)(
        static_cast<int>(surface.width()) - 1,
        static_cast<int>(std::ceil(textClip.x + textClip.width)) - 1);
    const int clipMaxY = (std::min)(
        static_cast<int>(surface.height()) - 1,
        static_cast<int>(std::ceil(textClip.y + textClip.height)) - 1);
    for (uint32_t row = 0; row < line.height; ++row) {
        const int py = originY + static_cast<int>(row);
        if (py < clipMinY || py > clipMaxY) continue;
        const uint8_t* coverage = line.alpha.data() +
                                  static_cast<size_t>(row) * line.width;
        for (uint32_t column = 0; column < line.width; ++column) {
            if (coverage[column] == 0) continue;
            const int px = originX + static_cast<int>(column);
            if (px < clipMinX || px > clipMaxX) continue;
            blendPixel(surface, px, py, node.textColor.r, node.textColor.g,
                       node.textColor.b,
                       colorAlpha * (coverage[column] / 255.0));
        }
    }
}

struct PointD {
    double x = 0.0;
    double y = 0.0;
};

struct FlatSubpath {
    std::vector<PointD> points;
    bool closed = false;
};

PointD mapShapePoint(const SceneShape& shape, double localX, double localY,
                     double originX, double originY) {
    const auto& transform = shape.transform;
    return {originX + transform.a * localX + transform.c * localY + transform.tx,
            originY + transform.b * localX + transform.d * localY + transform.ty};
}

double distance(PointD a, PointD b) {
    return std::hypot(b.x - a.x, b.y - a.y);
}

std::vector<FlatSubpath> flattenShape(const SceneShape& shape,
                                      double originX, double originY) {
    std::vector<FlatSubpath> subpaths;
    FlatSubpath current;
    PointD cursor{};
    bool hasCurrent = false;
    const auto flush = [&]() {
        if (!current.points.empty()) {
            subpaths.push_back(std::move(current));
            current = {};
        }
    };
    const auto startSubpath = [&](PointD point) {
        flush();
        current.points.push_back(point);
        cursor = point;
        hasCurrent = true;
    };
    const auto appendPoint = [&](PointD point) {
        if (!hasCurrent) {
            startSubpath(point);
            return;
        }
        if (current.points.empty() ||
            current.points.back().x != point.x ||
            current.points.back().y != point.y) {
            current.points.push_back(point);
        }
        cursor = point;
    };
    for (const auto& command : shape.path.commands) {
        switch (command.type) {
            case ScenePathCommand::Type::MoveTo: {
                startSubpath(mapShapePoint(shape, command.x1, command.y1,
                                           originX, originY));
                break;
            }
            case ScenePathCommand::Type::LineTo: {
                appendPoint(mapShapePoint(shape, command.x1, command.y1,
                                          originX, originY));
                break;
            }
            case ScenePathCommand::Type::QuadTo: {
                if (!hasCurrent) {
                    startSubpath(mapShapePoint(shape, command.x1, command.y1,
                                               originX, originY));
                    break;
                }
                const PointD control = mapShapePoint(
                    shape, command.x1, command.y1, originX, originY);
                const PointD end = mapShapePoint(
                    shape, command.x2, command.y2, originX, originY);
                const double length =
                    distance(cursor, control) + distance(control, end);
                const int steps = std::clamp(
                    static_cast<int>(std::ceil(length / 3.0)), 2, 64);
                const PointD start = cursor;
                for (int step = 1; step <= steps; ++step) {
                    const double t = static_cast<double>(step) / steps;
                    const double inverse = 1.0 - t;
                    const PointD point{
                        inverse * inverse * start.x +
                            2.0 * inverse * t * control.x + t * t * end.x,
                        inverse * inverse * start.y +
                            2.0 * inverse * t * control.y + t * t * end.y};
                    appendPoint(point);
                }
                break;
            }
            case ScenePathCommand::Type::CubicTo: {
                if (!hasCurrent) {
                    startSubpath(mapShapePoint(shape, command.x3, command.y3,
                                               originX, originY));
                    break;
                }
                const PointD control1 = mapShapePoint(
                    shape, command.x1, command.y1, originX, originY);
                const PointD control2 = mapShapePoint(
                    shape, command.x2, command.y2, originX, originY);
                const PointD end = mapShapePoint(
                    shape, command.x3, command.y3, originX, originY);
                const double length = distance(cursor, control1) +
                                      distance(control1, control2) +
                                      distance(control2, end);
                const int steps = std::clamp(
                    static_cast<int>(std::ceil(length / 3.0)), 2, 96);
                const PointD start = cursor;
                for (int step = 1; step <= steps; ++step) {
                    const double t = static_cast<double>(step) / steps;
                    const double inverse = 1.0 - t;
                    const PointD point{
                        inverse * inverse * inverse * start.x +
                            3.0 * inverse * inverse * t * control1.x +
                            3.0 * inverse * t * t * control2.x + t * t * t * end.x,
                        inverse * inverse * inverse * start.y +
                            3.0 * inverse * inverse * t * control1.y +
                            3.0 * inverse * t * t * control2.y + t * t * t * end.y};
                    appendPoint(point);
                }
                break;
            }
            case ScenePathCommand::Type::Close: {
                if (hasCurrent && !current.points.empty()) {
                    current.closed = true;
                    const PointD first = current.points.front();
                    if (current.points.size() > 1 &&
                        (current.points.back().x != first.x ||
                         current.points.back().y != first.y)) {
                        current.points.push_back(first);
                    }
                    cursor = first;
                }
                break;
            }
        }
    }
    flush();
    return subpaths;
}

bool pointInsideSubpaths(const std::vector<FlatSubpath>& subpaths,
                         double x, double y, bool evenOdd) {
    int winding = 0;
    bool parity = false;
    for (const auto& subpath : subpaths) {
        const auto& points = subpath.points;
        if (points.size() < 2) continue;
        const size_t edgeCount =
            (subpath.closed && points.size() > 1 &&
             (points.back().x != points.front().x ||
              points.back().y != points.front().y))
                ? points.size()
                : points.size() - 1;
        for (size_t index = 0; index < edgeCount; ++index) {
            const PointD a = points[index];
            const PointD b = points[(index + 1) % points.size()];
            if ((a.y <= y) == (b.y <= y)) continue;
            const double intersection =
                a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y);
            if (intersection <= x) continue;
            if (a.y <= y) {
                ++winding;
            } else {
                --winding;
            }
            parity = !parity;
        }
    }
    return evenOdd ? parity : winding != 0;
}

void drawFilledShape(SoftwareSurface& surface, const SceneShape& shape,
                     const std::vector<FlatSubpath>& subpaths,
                     double opacity, const RectD& clip) {
    if (!shape.fillEnabled) return;
    const double alpha = (shape.fillColor.a / 255.0) * clamp01(opacity);
    if (alpha <= 0.0) return;
    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    for (const auto& subpath : subpaths) {
        for (const PointD point : subpath.points) {
            minX = (std::min)(minX, point.x);
            minY = (std::min)(minY, point.y);
            maxX = (std::max)(maxX, point.x);
            maxY = (std::max)(maxY, point.y);
        }
    }
    if (!(maxX >= minX) || !(maxY >= minY)) return;
    const RectD visible = intersectRect(
        {minX, minY, maxX - minX, maxY - minY}, clip);
    if (visible.width <= 0.0 || visible.height <= 0.0) return;
    const int clipMinX = (std::max)(0, static_cast<int>(std::floor(visible.x)));
    const int clipMinY = (std::max)(0, static_cast<int>(std::floor(visible.y)));
    const int clipMaxX = (std::min)(
        static_cast<int>(surface.width()) - 1,
        static_cast<int>(std::ceil(visible.x + visible.width)) - 1);
    const int clipMaxY = (std::min)(
        static_cast<int>(surface.height()) - 1,
        static_cast<int>(std::ceil(visible.y + visible.height)) - 1);
    constexpr int kSamples = 4;
    constexpr double kSampleCount = kSamples * kSamples;
    for (int y = clipMinY; y <= clipMaxY; ++y) {
        for (int x = clipMinX; x <= clipMaxX; ++x) {
            int hits = 0;
            for (int sy = 0; sy < kSamples; ++sy) {
                const double py = static_cast<double>(y) +
                                  (sy + 0.5) / kSamples;
                for (int sx = 0; sx < kSamples; ++sx) {
                    const double px = static_cast<double>(x) +
                                      (sx + 0.5) / kSamples;
                    if (pointInsideSubpaths(subpaths, px, py,
                                            shape.evenOdd)) {
                        ++hits;
                    }
                }
            }
            if (hits > 0) {
                blendPixel(surface, x, y, shape.fillColor.r,
                           shape.fillColor.g, shape.fillColor.b,
                           alpha * (hits / kSampleCount));
            }
        }
    }
}

void drawStrokedShape(SoftwareSurface& surface, const SceneShape& shape,
                      const std::vector<FlatSubpath>& subpaths,
                      double opacity, const RectD& clip) {
    if (!shape.strokeEnabled || !(shape.strokeWidth > 0.0)) return;
    const double alpha = (shape.strokeColor.a / 255.0) * clamp01(opacity);
    if (alpha <= 0.0) return;
    struct Segment { PointD a; PointD b; };
    std::vector<Segment> segments;
    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();
    const auto addSegment = [&](PointD a, PointD b) {
        if (a.x == b.x && a.y == b.y) return;
        segments.push_back({a, b});
        minX = (std::min)({minX, a.x, b.x});
        minY = (std::min)({minY, a.y, b.y});
        maxX = (std::max)({maxX, a.x, b.x});
        maxY = (std::max)({maxY, a.y, b.y});
    };
    for (const auto& subpath : subpaths) {
        const auto& points = subpath.points;
        if (points.size() < 2) continue;
        for (size_t index = 0; index + 1 < points.size(); ++index) {
            addSegment(points[index], points[index + 1]);
        }
        if (subpath.closed && (points.front().x != points.back().x ||
                               points.front().y != points.back().y)) {
            addSegment(points.back(), points.front());
        }
    }
    if (segments.empty()) return;
    const double halfWidth = shape.strokeWidth * 0.5;
    const RectD visible = intersectRect(
        {minX - halfWidth - 1.0, minY - halfWidth - 1.0,
         maxX - minX + shape.strokeWidth + 2.0,
         maxY - minY + shape.strokeWidth + 2.0},
        clip);
    if (visible.width <= 0.0 || visible.height <= 0.0) return;
    const int clipMinX = (std::max)(0, static_cast<int>(std::floor(visible.x)));
    const int clipMinY = (std::max)(0, static_cast<int>(std::floor(visible.y)));
    const int clipMaxX = (std::min)(
        static_cast<int>(surface.width()) - 1,
        static_cast<int>(std::ceil(visible.x + visible.width)) - 1);
    const int clipMaxY = (std::min)(
        static_cast<int>(surface.height()) - 1,
        static_cast<int>(std::ceil(visible.y + visible.height)) - 1);
    const double halfWidthSquared = halfWidth * halfWidth;
    const auto nearSegment = [&](double px, double py, const Segment& segment) {
        const double dx = segment.b.x - segment.a.x;
        const double dy = segment.b.y - segment.a.y;
        const double lengthSquared = dx * dx + dy * dy;
        double t = 0.0;
        if (lengthSquared > 0.0) {
            t = ((px - segment.a.x) * dx + (py - segment.a.y) * dy) /
                lengthSquared;
            t = std::clamp(t, 0.0, 1.0);
        }
        const double nearestX = segment.a.x + t * dx;
        const double nearestY = segment.a.y + t * dy;
        const double distanceX = px - nearestX;
        const double distanceY = py - nearestY;
        return distanceX * distanceX + distanceY * distanceY <=
               halfWidthSquared;
    };
    constexpr int kSamples = 4;
    constexpr double kSampleCount = kSamples * kSamples;
    for (int y = clipMinY; y <= clipMaxY; ++y) {
        for (int x = clipMinX; x <= clipMaxX; ++x) {
            int hits = 0;
            for (int sy = 0; sy < kSamples; ++sy) {
                const double py = static_cast<double>(y) +
                                  (sy + 0.5) / kSamples;
                for (int sx = 0; sx < kSamples; ++sx) {
                    const double px = static_cast<double>(x) +
                                      (sx + 0.5) / kSamples;
                    bool inside = false;
                    for (const auto& segment : segments) {
                        if (nearSegment(px, py, segment)) {
                            inside = true;
                            break;
                        }
                    }
                    if (inside) ++hits;
                }
            }
            if (hits > 0) {
                blendPixel(surface, x, y, shape.strokeColor.r,
                           shape.strokeColor.g, shape.strokeColor.b,
                           alpha * (hits / kSampleCount));
            }
        }
    }
}

void drawShapeText(SoftwareSurface& surface, const SceneShape& shape,
                   double originX, double originY, double opacity,
                   const RectD& clip) {
    if (shape.text.empty()) return;
    detail::RasterizedTextLine line;
    if (!detail::rasterizeTextLine(shape.text, shape.fontSize, line,
                                   shape.fontFamily, shape.fontWeight) ||
        line.width == 0 || line.height == 0 || line.alpha.empty()) {
        return;
    }
    const auto& transform = shape.transform;
    const double determinant =
        transform.a * transform.d - transform.b * transform.c;
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-12) return;
    const double localX0 = static_cast<double>(line.originX);
    const double localY0 = static_cast<double>(line.originY);
    const double localX1 = localX0 + static_cast<double>(line.width);
    const double localY1 = localY0 + static_cast<double>(line.height);
    const PointD corners[4] = {
        mapShapePoint(shape, localX0, localY0, originX, originY),
        mapShapePoint(shape, localX1, localY0, originX, originY),
        mapShapePoint(shape, localX1, localY1, originX, originY),
        mapShapePoint(shape, localX0, localY1, originX, originY)};
    double minX = corners[0].x;
    double maxX = corners[0].x;
    double minY = corners[0].y;
    double maxY = corners[0].y;
    for (const auto& corner : corners) {
        minX = (std::min)(minX, corner.x);
        maxX = (std::max)(maxX, corner.x);
        minY = (std::min)(minY, corner.y);
        maxY = (std::max)(maxY, corner.y);
    }
    RectD visible = intersectRect(
        {minX, minY, maxX - minX, maxY - minY}, clip);
    if (visible.width <= 0.0 || visible.height <= 0.0) return;
    const double colorAlpha = (shape.fillColor.a / 255.0) * clamp01(opacity);
    if (colorAlpha <= 0.0) return;
    const int minPixelX = (std::max)(0, static_cast<int>(std::floor(visible.x)));
    const int minPixelY = (std::max)(0, static_cast<int>(std::floor(visible.y)));
    const int maxPixelX = (std::min)(
        static_cast<int>(surface.width()) - 1,
        static_cast<int>(std::ceil(visible.x + visible.width)) - 1);
    const int maxPixelY = (std::min)(
        static_cast<int>(surface.height()) - 1,
        static_cast<int>(std::ceil(visible.y + visible.height)) - 1);
    const double invA = transform.d / determinant;
    const double invB = -transform.b / determinant;
    const double invC = -transform.c / determinant;
    const double invD = transform.a / determinant;
    const auto coverageAt = [&](int column, int row) -> double {
        if (column < 0 || row < 0 ||
            static_cast<uint32_t>(column) >= line.width ||
            static_cast<uint32_t>(row) >= line.height) {
            return 0.0;
        }
        return line.alpha[static_cast<size_t>(row) * line.width +
                          static_cast<size_t>(column)] /
               255.0;
    };
    const double sampleMinX = -0.5;
    const double sampleMaxX = static_cast<double>(line.width) - 0.5;
    const double sampleMinY = -0.5;
    const double sampleMaxY = static_cast<double>(line.height) - 0.5;
    for (int py = minPixelY; py <= maxPixelY; ++py) {
        const double sceneY = static_cast<double>(py) + 0.5 - originY;
        for (int px = minPixelX; px <= maxPixelX; ++px) {
            const double sceneX = static_cast<double>(px) + 0.5 - originX;
            const double dx = sceneX - transform.tx;
            const double dy = sceneY - transform.ty;
            const double localX = invA * dx + invC * dy;
            const double localY = invB * dx + invD * dy;
            const double fx = localX - localX0 - 0.5;
            const double fy = localY - localY0 - 0.5;
            if (fx < sampleMinX || fx > sampleMaxX ||
                fy < sampleMinY || fy > sampleMaxY) {
                continue;
            }
            const int x0 = static_cast<int>(std::floor(fx));
            const int y0 = static_cast<int>(std::floor(fy));
            const double tx = fx - x0;
            const double ty = fy - y0;
            const double top =
                coverageAt(x0, y0) * (1.0 - tx) +
                coverageAt(x0 + 1, y0) * tx;
            const double bottom =
                coverageAt(x0, y0 + 1) * (1.0 - tx) +
                coverageAt(x0 + 1, y0 + 1) * tx;
            const double coverage = top * (1.0 - ty) + bottom * ty;
            if (coverage <= 0.0) continue;
            blendPixel(surface, px, py, shape.fillColor.r, shape.fillColor.g,
                       shape.fillColor.b, colorAlpha * coverage);
        }
    }
}

void drawShape(SoftwareSurface& surface, const RectD& bounds,
               const SceneShape& shape, double opacity, const RectD& clip) {
    RectD shapeClip = intersectRect(clip, bounds);
    if (shape.hasClipRect) {
        const RectD localClip{
            bounds.x + shape.clipRect.x, bounds.y + shape.clipRect.y,
            shape.clipRect.width, shape.clipRect.height};
        shapeClip = intersectRect(shapeClip, localClip);
    }
    if (shapeClip.width <= 0.0 || shapeClip.height <= 0.0) return;
    if (!shape.path.empty()) {
        const auto subpaths = flattenShape(shape, bounds.x, bounds.y);
        if (!subpaths.empty()) {
            drawFilledShape(surface, shape, subpaths, opacity, shapeClip);
            drawStrokedShape(surface, shape, subpaths, opacity, shapeClip);
        }
    }
    if (!shape.text.empty()) {
        drawShapeText(surface, shape, bounds.x, bounds.y, opacity, shapeClip);
    }
}

void renderNode(const SceneNode& node, double parentX, double parentY,
                const RectD& clip, double inheritedOpacity,
                SoftwareSurface& surface, SceneRenderStats* stats) {
    if (node.hidden) return;
    if (stats != nullptr) ++stats->nodesVisited;
    const RectD bounds{
        parentX + node.frame.x, parentY + node.frame.y,
        node.frame.width, node.frame.height};
    const double opacity = clamp01(inheritedOpacity * clamp01(node.opacity));
    if (bounds.width > 0.0 && bounds.height > 0.0) {
        if (node.background.a != 0) {
            fillRoundedRect(surface, bounds, node.cornerRadius,
                            node.background, opacity, clip);
        }
        if (!node.imagePixels.empty()) {
            blitImage(surface, bounds, node, opacity, clip);
        }
        for (const auto& shape : node.shapes) {
            drawShape(surface, bounds, shape, opacity, clip);
        }
        if (node.border.a != 0 && node.borderWidth > 0.0) {
            strokeRoundedRect(surface, bounds, node.cornerRadius,
                              node.borderWidth, node.border, opacity, clip);
        }
        if (!node.text.empty()) {
            drawText(surface, bounds, node, opacity, clip);
        }
    }
    if (stats != nullptr) ++stats->nodesRendered;
    RectD childClip = clip;
    if (node.clipsToBounds) {
        childClip = intersectRect(clip, bounds);
        if (childClip.width <= 0.0 || childClip.height <= 0.0) return;
    }
    for (const auto& child : node.children) {
        if (child) {
            renderNode(*child, bounds.x, bounds.y, childClip, opacity,
                       surface, stats);
        }
    }
}

}  // namespace

bool SoftwareSceneRenderer::render(const SceneNode& root,
                                   SoftwareSurface& surface,
                                   ColorRGBA clearColor,
                                   SceneRenderStats* stats) {
    if (surface.width() == 0 || surface.height() == 0) return false;
    surface.clear(clearColor.r, clearColor.g, clearColor.b, clearColor.a);
    if (stats != nullptr) *stats = {};
    const RectD clip{0.0, 0.0, static_cast<double>(surface.width()),
                     static_cast<double>(surface.height())};
    renderNode(root, 0.0, 0.0, clip, 1.0, surface, stats);
    return true;
}

uint32_t SoftwareSceneRenderer::measureTextWidth(std::string_view text,
                                                 double fontSize) {
    if (text.empty()) return 0;
    const double width = detail::measureTextLineWidth(text, fontSize);
    if (!(width > 0.0)) return 0;
    return static_cast<uint32_t>(std::ceil(width));
}

uint32_t SoftwareSceneRenderer::textLineHeight(double fontSize) {
    const double height = detail::textLineHeightForFont(fontSize);
    if (!(height > 0.0)) return 1;
    return static_cast<uint32_t>(std::ceil(height));
}

}  // namespace mosaic::graphics
