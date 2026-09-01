/*
 * Mosaic — guest input geometry.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-free aspect-fit viewport and pointer coordinate mapping.
 * Changelog:
 * - 2026-08-29: initial unified host-to-guest geometry contract.
 */
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace mosaic::runtime {

struct InputPoint {
    double x = 0.0;
    double y = 0.0;
};

struct InputSize {
    double width = 0.0;
    double height = 0.0;
};

struct InputRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

inline bool validInputSize(InputSize size) noexcept {
    return std::isfinite(size.width) && std::isfinite(size.height) &&
           size.width > 0.0 && size.height > 0.0;
}

inline InputRect aspectFitInputRect(InputSize container, InputSize content) noexcept {
    if (!validInputSize(container) || !validInputSize(content)) return {};
    const double scale = std::min(container.width / content.width,
                                  container.height / content.height);
    if (!std::isfinite(scale) || scale <= 0.0) return {};
    const double width = content.width * scale;
    const double height = content.height * scale;
    return {
        (container.width - width) * 0.5,
        (container.height - height) * 0.5,
        width,
        height,
    };
}

inline bool inputPointInsideRect(InputPoint point, InputRect rect) noexcept {
    if (!std::isfinite(point.x) || !std::isfinite(point.y) ||
        rect.width <= 0.0 || rect.height <= 0.0) return false;
    return point.x >= rect.x && point.y >= rect.y &&
           point.x <= rect.x + rect.width &&
           point.y <= rect.y + rect.height;
}

inline InputPoint clampInputPoint(InputPoint point, InputRect rect) noexcept {
    return {
        std::clamp(point.x, rect.x, rect.x + rect.width),
        std::clamp(point.y, rect.y, rect.y + rect.height),
    };
}

inline double guestUpperBound(double extent) noexcept {
    if (!std::isfinite(extent) || extent <= 0.0) return 0.0;
    return std::nextafter(extent, 0.0);
}

/// Maps one UIKit/host point through the exact aspect-fit viewport used to
/// present the guest. When `clampOutside` is true, points outside the viewport
/// are projected to the closest guest edge. This is required for an active
/// drag so crossing letterbox pixels cannot drop mouse-up or drag events.
inline bool mapHostPointToGuest(InputPoint hostPoint,
                                InputSize container,
                                InputSize source,
                                InputSize logical,
                                bool clampOutside,
                                InputPoint& logicalOut,
                                InputRect* viewportOut = nullptr) noexcept {
    if (!validInputSize(container) || !validInputSize(logical)) return false;
    if (!validInputSize(source)) source = logical;
    const InputRect viewport = aspectFitInputRect(container, source);
    if (viewportOut != nullptr) *viewportOut = viewport;
    if (viewport.width <= 0.0 || viewport.height <= 0.0) return false;

    if (!inputPointInsideRect(hostPoint, viewport)) {
        if (!clampOutside) return false;
        hostPoint = clampInputPoint(hostPoint, viewport);
    }

    const double normalizedX = std::clamp((hostPoint.x - viewport.x) / viewport.width,
                                          0.0, 1.0);
    const double normalizedY = std::clamp((hostPoint.y - viewport.y) / viewport.height,
                                          0.0, 1.0);
    logicalOut.x = std::min(normalizedX * logical.width, guestUpperBound(logical.width));
    logicalOut.y = std::min(normalizedY * logical.height, guestUpperBound(logical.height));
    return std::isfinite(logicalOut.x) && std::isfinite(logicalOut.y);
}

/// Remote trackpads already describe a point in guest-content normalized
/// coordinates. Mapping it through host view geometry again would introduce
/// letterbox dead zones, so this path goes directly to guest logical space.
inline bool mapNormalizedPointToGuest(InputPoint normalized,
                                      InputSize logical,
                                      InputPoint& logicalOut) noexcept {
    if (!validInputSize(logical) || !std::isfinite(normalized.x) ||
        !std::isfinite(normalized.y)) return false;
    const double x = std::clamp(normalized.x, 0.0, 1.0);
    const double y = std::clamp(normalized.y, 0.0, 1.0);
    logicalOut.x = std::min(x * logical.width, guestUpperBound(logical.width));
    logicalOut.y = std::min(y * logical.height, guestUpperBound(logical.height));
    return true;
}

}  // namespace mosaic::runtime
