/*
 * Mosaic — framework router contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/routing/FrameworkRouter.h>

#include <cassert>
#include <string>

int main() {
    mosaic::routing::FrameworkRouter router;
    router.addRoute("/System/Library/Frameworks/AppKit.framework/AppKit",
                    {"@mosaic/AppKit", false});
    router.addRoute("/System/Library/Frameworks/OpenGL.framework/OpenGL",
                    {"@mosaic/OpenGL", false});

    const auto appKit = router.resolve("/System/Library/Frameworks/AppKit.framework/AppKit");
    assert(appKit);
    assert(appKit->targetInstallName == "@mosaic/AppKit");
    assert(!appKit->forwardsToHost);

    const auto openGL = router.resolve(
        "/System/Library/Frameworks/OpenGL.framework/Versions/A/OpenGL");
    assert(openGL);
    assert(openGL->targetInstallName == "@mosaic/OpenGL");
    assert(!openGL->forwardsToHost);

    const std::string unknownFramework =
        "/System/Library/Frameworks/ImageIO.framework/ImageIO";
    const auto imageIO = router.resolve(unknownFramework);
    assert(imageIO);
    assert(imageIO->forwardsToHost);
    assert(imageIO->targetInstallName == unknownFramework);

    const auto versioned = router.resolve(
        "/System/Library/Frameworks/ImageIO.framework/Versions/A/ImageIO");
    assert(versioned);
    assert(versioned->forwardsToHost);
    assert(versioned->targetInstallName == unknownFramework);

    const auto dylib = router.resolve("/usr/lib/libcompression.dylib");
    assert(dylib);
    assert(dylib->forwardsToHost);

    assert(!router.resolve("@rpath/Untrusted.framework/Untrusted"));
    assert(!router.resolve("/tmp/fake.dylib"));
    return 0;
}
