/*
 * Mosaic — guest window protocol contract tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies strict runtime-neutral window framing and legacy Qt decode.
 */
#include <iostream>
#include <string>

#include <mosaic/core/GuestWindowProtocol.h>

#include "TestSupport.h"

int main() {
    using namespace mosaic::core;

    GuestWindowSurfaceUpdate update;
    update.surfaceID = 41;
    update.surfaceWidth = 1280;
    update.surfaceHeight = 720;
    update.inputKey = "slot0-gen7";
    update.windowID = 99;
    update.x = -20;
    update.y = 30;
    update.width = 640;
    update.height = 480;
    update.zOrder = 7;
    update.visible = true;
    update.alive = true;
    update.screenWidth = 1194;
    update.screenHeight = 834;

    const std::string encoded = encodeGuestWindowSurfaceUpdate(update);
    require(encoded.starts_with(kGuestWindowSurfaceMarker),
            "generic guest window marker is emitted");

    GuestWindowSurfaceUpdate decoded;
    require(decodeGuestWindowSurfaceLine(encoded, decoded) &&
                decoded.surfaceID == update.surfaceID &&
                decoded.inputKey == update.inputKey &&
                decoded.windowID == update.windowID &&
                decoded.x == update.x && decoded.y == update.y &&
                decoded.width == update.width && decoded.height == update.height &&
                decoded.zOrder == update.zOrder && decoded.visible && decoded.alive &&
                decoded.screenWidth == update.screenWidth &&
                decoded.screenHeight == update.screenHeight,
            "generic guest window record round-trips without losing window state");

    const std::string legacy =
        std::string(kLegacyQtWindowSurfaceMarker) +
        "41,1280,720,slot0-gen7,99,-20,30,640,480,7,1,1,1194,834";
    GuestWindowSurfaceUpdate legacyDecoded;
    require(decodeGuestWindowSurfaceLine(legacy, legacyDecoded) &&
                legacyDecoded.windowID == update.windowID && legacyDecoded.visible,
            "legacy Qt window marker remains decode-compatible during migration");

    GuestWindowSurfaceUpdate metadata = update;
    metadata.surfaceID = 0;
    metadata.surfaceWidth = 0;
    metadata.surfaceHeight = 0;
    require(!encodeGuestWindowSurfaceUpdate(metadata).empty(),
            "metadata-only window updates remain valid before the first IOSurface");

    GuestWindowSurfaceUpdate invalidToken = update;
    invalidToken.inputKey = "slot,escape";
    require(encodeGuestWindowSurfaceUpdate(invalidToken).empty(),
            "protocol token cannot inject additional comma-separated fields");

    GuestWindowSurfaceUpdate externalSurface = update;
    externalSurface.surfaceID = 0;
    require(!encodeGuestWindowSurfaceUpdate(externalSurface).empty(),
            "SurfaceSlot-backed windows retain dimensions without an IOSurface id");

    GuestWindowSurfaceUpdate partialSurface = externalSurface;
    partialSurface.surfaceHeight = 0;
    require(encodeGuestWindowSurfaceUpdate(partialSurface).empty(),
            "external surface dimensions must remain complete or all-zero");

    GuestWindowSurfaceUpdate malformed;
    require(!decodeGuestWindowSurfaceLine(
                std::string(kGuestWindowSurfaceMarker) +
                "1,64,64,key,7,0,0,64,64,1,2,1,100,100", malformed),
            "boolean fields reject non-binary values");
    require(!decodeGuestWindowSurfaceLine(
                std::string(kGuestWindowSurfaceMarker) +
                "1,64,64,key,7,0,0,64,64,1,1,1,100,100,extra", malformed),
            "extra protocol fields fail closed");
    require(!decodeGuestWindowSurfaceLine(
                std::string(kGuestWindowSurfaceMarker) +
                "1,64,64,key,0,0,0,64,64,1,1,1,100,100", malformed),
            "zero guest window identity fails closed");

    std::cout << "mosaic guest window protocol tests passed\n";
    return 0;
}
