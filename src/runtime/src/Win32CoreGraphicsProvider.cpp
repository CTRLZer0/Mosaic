// Mosaic — Win32 translated CoreGraphics/MT provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreGraphicsProvider.h"

#if defined(_WIN32)
#include "Win32ProviderBridge.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <cstring>
#include <string>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

namespace mosaic::runtime::detail {
namespace {
constexpr uint64_t kMainDisplay = 1;

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

bool validDisplay(uint64_t display) { return display == kMainDisplay; }
uint64_t screenWidth() {
    const int value = GetSystemMetrics(SM_CXSCREEN);
    return value > 0 ? static_cast<uint64_t>(value) : 0;
}

uint64_t screenHeight() {
    const int value = GetSystemMetrics(SM_CYSCREEN);
    return value > 0 ? static_cast<uint64_t>(value) : 0;
}

void setVectorDouble(exec::AArch64GuestServiceCallFrame& frame,
                     size_t index, double value) {
    std::memcpy(&frame.vectors[index][0], &value, sizeof(value));
    frame.vectors[index][1] = 0;
}

void physicalScreenMillimetres(double& width, double& height) {
    HDC dc = GetDC(nullptr);
    if (dc != nullptr) {
        width = static_cast<double>(GetDeviceCaps(dc, HORZSIZE));
        height = static_cast<double>(GetDeviceCaps(dc, VERTSIZE));
        ReleaseDC(nullptr, dc);
    }
    if (width <= 0.0) width = static_cast<double>(screenWidth()) / 96.0 * 25.4;
    if (height <= 0.0) height = static_cast<double>(screenHeight()) / 96.0 * 25.4;
}
bool supported(std::string_view symbol) {
    return symbol == "CGMainDisplayID" ||
           symbol == "CGDisplayPixelsWide" ||
           symbol == "CGDisplayPixelsHigh" ||
           symbol == "CGDisplayScreenSize";
}

}  // namespace

bool isWin32CoreGraphicsInstallName(std::string_view installName) {
    return installName == "@rpath/MT.framework/MT" ||
           installName == "MT" ||
           installName == "/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics" ||
           installName == "/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics";
}

core::Status bindWin32CoreGraphicsProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    const std::string symbol(bareSymbol(symbolName));
    if (!supported(symbol)) {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }
    handled = true;
    return bindWin32ProviderCall("MT", symbolName, bridge,
        [symbol](auto& frame) -> core::Status {
            if (symbol == "CGMainDisplayID") {
                frame.generalPurpose[0] = kMainDisplay;
                return core::Status::ok();
            }
            const uint64_t display = frame.generalPurpose[0];
            if (symbol == "CGDisplayPixelsWide") {
                frame.generalPurpose[0] = validDisplay(display) ? screenWidth() : 0;
                return core::Status::ok();
            }
            if (symbol == "CGDisplayPixelsHigh") {
                frame.generalPurpose[0] = validDisplay(display) ? screenHeight() : 0;
                return core::Status::ok();
            }
            double width = 0.0;
            double height = 0.0;
            if (validDisplay(display)) physicalScreenMillimetres(width, height);
            setVectorDouble(frame, 0, width);
            setVectorDouble(frame, 1, height);
            return core::Status::ok();
        }, guestAddress);
}

}  // namespace mosaic::runtime::detail
#endif
