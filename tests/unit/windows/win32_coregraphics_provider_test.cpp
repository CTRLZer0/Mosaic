// Mosaic — Win32 CoreGraphics provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32CoreGraphicsProvider.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string_view>
#include <vector>

#include <mosaic/appkit/SceneGraphicsContext.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
}

int main() {
    namespace runtime = mosaic::runtime::detail;
    require(runtime::isWin32CoreGraphicsInstallName("@rpath/MT.framework/MT"),
            "MT is recognized as CoreGraphics");

    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");
    auto invoke = [&](std::string_view symbol, uint64_t argument, size_t count) {
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32CoreGraphicsProviderSymbol(
            symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "CoreGraphics symbol binds");
        std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{bridge.memoryRegion()};
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments[0] = argument;
        call.argumentCount = count;
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "CoreGraphics trampoline executes");
        return result.x0;
    };

    const uint64_t display = invoke("_CGMainDisplayID", 0, 0);
    require(display == 1, "main display token is stable");
    require(invoke("_CGDisplayPixelsWide", display, 1) > 0,
            "main display has positive pixel width");
    require(invoke("_CGDisplayPixelsHigh", display, 1) > 0,
            "main display has positive pixel height");
    require(invoke("_CGDisplayPixelsWide", 999, 1) == 0,
            "unknown display has no pixel width");

    auto invokeCall = [&](std::string_view symbol,
                          const std::array<uint64_t, 8>& arguments,
                          size_t argumentCount,
                          const std::array<double, 8>& vectors,
                          size_t vectorCount)
        -> mosaic::exec::AArch64GuestCallResult {
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32CoreGraphicsProviderSymbol(
            symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "CoreGraphics symbol binds");
        std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
            bridge.memoryRegion()};
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = arguments;
        call.argumentCount = argumentCount;
        for (size_t index = 0; index < vectorCount && index < 8; ++index) {
            uint64_t bits = 0;
            std::memcpy(&bits, &vectors[index], sizeof(bits));
            call.vectorArguments[index][0] = bits;
        }
        call.vectorArgumentCount = vectorCount;
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "CoreGraphics trampoline executes");
        return result;
    };

    // CoreGraphics colors bridge to the scene graphics color registry.
    const auto redResult = invokeCall(
        "_CGColorCreateGenericRGB", {}, 0,
        {1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0}, 4);
    const uint64_t redColor = redResult.x0;
    require(redColor != 0, "CGColorCreateGenericRGB returns a color handle");
    const auto alphaResult = invokeCall(
        "_CGColorGetAlpha", {redColor}, 1, {}, 0);
    double alpha = 0.0;
    std::memcpy(&alpha, &alphaResult.v0[0], sizeof(alpha));
    require(std::abs(alpha - 1.0) < 1e-6,
            "CGColorGetAlpha returns the color alpha in v0");
    const auto spaceResult = invokeCall(
        "_CGColorSpaceCreateDeviceRGB", {}, 0, {}, 0);
    require(spaceResult.x0 != 0,
            "CGColorSpaceCreateDeviceRGB returns a color space handle");
    require(invokeCall("_CGColorSpaceGetNumberOfComponents",
                       {spaceResult.x0}, 1, {}, 0).x0 == 3,
            "RGB color space reports three components");

    // Context state and path calls route through the shared scene graphics
    // context instead of failing as unsupported CoreGraphics symbols.
    const auto context = mosaic::appkit::createSceneGraphicsContext();
    require(context != 0, "scene graphics context is created");
    require(invokeCall("_CGContextSetRGBFillColor", {context}, 1,
                       {1.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0}, 4).x0 == 0,
            "CGContextSetRGBFillColor is handled");
    require(invokeCall("_CGContextClipToRect", {context}, 1,
                       {1.0, 2.0, 30.0, 40.0, 0.0, 0.0, 0.0, 0.0}, 4).x0 == 0,
            "CGContextClipToRect is handled");
    double clipRect[4]{};
    require(mosaic::appkit::getSceneGraphicsClipRect(context, clipRect) &&
                clipRect[0] == 1.0 && clipRect[1] == 2.0 &&
                clipRect[2] == 30.0 && clipRect[3] == 40.0,
            "CGContextClipToRect updates the scene clip");
    require(invokeCall("_CGContextResetClip", {context}, 1, {}, 0).x0 == 0 &&
                !mosaic::appkit::getSceneGraphicsClipRect(context, clipRect),
            "CGContextResetClip clears the scene clip");
    require(invokeCall("_CGContextTranslateCTM", {context}, 1,
                       {10.0, 20.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}, 2).x0 == 0,
            "CGContextTranslateCTM is handled");
    double a = 0.0, b = 0.0, c = 0.0, d = 0.0, tx = 0.0, ty = 0.0;
    mosaic::appkit::getSceneGraphicsTransform(context, a, b, c, d, tx, ty);
    require(std::abs(tx - 10.0) < 1e-6 && std::abs(ty - 20.0) < 1e-6,
            "CGContextTranslateCTM updates the scene transform");
    invokeCall("_CGContextBeginPath", {context}, 1, {}, 0);
    invokeCall("_CGContextMoveToPoint", {context}, 1,
               {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}, 2);
    invokeCall("_CGContextAddLineToPoint", {context}, 1,
               {12.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}, 2);
    invokeCall("_CGContextAddLineToPoint", {context}, 1,
               {12.0, 8.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0}, 2);
    invokeCall("_CGContextClosePath", {context}, 1, {}, 0);
    invokeCall("_CGContextFillPath", {context}, 1, {}, 0);

    // CGPath objects use the same path model and can be copied into a context.
    const uint64_t path = invokeCall("_CGPathCreateMutable", {}, 0, {}, 0).x0;
    require(path != 0, "CGPathCreateMutable returns a path handle");
    invokeCall("_CGPathAddRect", {path, 0}, 2,
               {1.0, 2.0, 30.0, 40.0, 0.0, 0.0, 0.0, 0.0}, 4);
    const uint64_t copied = invokeCall("_CGPathCreateCopy", {path}, 1, {}, 0).x0;
    require(copied != 0 && copied != path,
            "CGPathCreateCopy produces an independent path handle");
    require(invokeCall("_CGPathIsEmpty", {copied}, 1, {}, 0).x0 == 0,
            "copied CGPath retains its rectangle");
    invokeCall("_CGContextBeginPath", {context}, 1, {}, 0);
    invokeCall("_CGContextAddPath", {context, copied}, 2, {}, 0);
    invokeCall("_CGContextStrokePath", {context}, 1, {}, 0);
    invokeCall("_CGPathRelease", {path}, 1, {}, 0);
    invokeCall("_CGPathRelease", {copied}, 1, {}, 0);
    mosaic::appkit::releaseSceneGraphicsContext(context);
    mosaic::appkit::releaseSceneGraphicsColor(redColor);

    std::cout << "Win32 CoreGraphics provider contracts passed\n";
    return 0;
}
