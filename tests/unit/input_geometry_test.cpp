/*
 * Mosaic — guest input geometry tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/InputGeometry.h>

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "input geometry failure: " << message << '\n';
        std::exit(1);
    }
}

bool near(double a, double b, double epsilon = 0.001) {
    return std::fabs(a - b) <= epsilon;
}

}  // namespace

int main() {
    using namespace mosaic::runtime;

    const InputSize container{1024.0, 768.0};
    const InputSize source{1920.0, 1080.0};
    const InputSize logical{1920.0, 1080.0};

    const InputRect viewport = aspectFitInputRect(container, source);
    require(near(viewport.x, 0.0) && near(viewport.y, 96.0),
            "16:9 content is vertically centered in 4:3 container");
    require(near(viewport.width, 1024.0) && near(viewport.height, 576.0),
            "aspect-fit viewport retains source aspect ratio");

    InputPoint mapped{};
    require(mapHostPointToGuest({512.0, 384.0}, container, source, logical,
                                false, mapped),
            "center point maps inside guest");
    require(near(mapped.x, 960.0) && near(mapped.y, 540.0),
            "center mapping is exact");

    require(!mapHostPointToGuest({512.0, 30.0}, container, source, logical,
                                 false, mapped),
            "letterbox point is rejected for a new pointer sequence");
    require(mapHostPointToGuest({512.0, 30.0}, container, source, logical,
                                true, mapped),
            "active drag can clamp through letterbox");
    require(near(mapped.x, 960.0) && near(mapped.y, 0.0),
            "letterbox clamp projects to nearest guest edge");

    require(mapHostPointToGuest({1024.0, 384.0}, container, source, logical,
                                true, mapped),
            "right edge is mappable");
    require(mapped.x < logical.width && mapped.x > 1919.0,
            "right edge never produces an out-of-range logical coordinate");

    require(mapNormalizedPointToGuest({0.5, 0.25}, logical, mapped),
            "normalized remote input maps directly");
    require(near(mapped.x, 960.0) && near(mapped.y, 270.0),
            "normalized remote input has no host-letterbox distortion");

    require(mapNormalizedPointToGuest({-2.0, 8.0}, logical, mapped),
            "normalized remote input clamps safely");
    require(near(mapped.x, 0.0) && mapped.y < logical.height && mapped.y > 1079.0,
            "normalized clamp stays within guest logical bounds");

    std::cout << "mosaic input geometry tests passed\n";
    return 0;
}
