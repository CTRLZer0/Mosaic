// Mosaic — Win32 translated CoreGraphics/MT provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreGraphicsProvider.h"

#if defined(_WIN32)
#include "Win32ProviderBridge.h"
#include "Win32CoreFoundationRuntime.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

namespace mosaic::runtime::detail {
namespace {
constexpr uint64_t kMainDisplay = 1;

struct Point64 { double x = 0.0; double y = 0.0; };
struct Size64 { double width = 0.0; double height = 0.0; };
struct Rect64 { Point64 origin{}; Size64 size{}; };
struct AffineTransform64 {
    double a = 1.0; double b = 0.0; double c = 0.0;
    double d = 1.0; double tx = 0.0; double ty = 0.0;
};

struct CoreGraphicsData {
    AffineTransform64 identity{};
    Point64 pointZero{};
    Rect64 rectInfinite{};
    std::array<uint64_t, 13> stringSlots{};
};

struct State {
    std::once_flag once;
    CoreGraphicsData data{};
    bool ready = false;
};

State& state() {
    static State value;
    return value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

core::Status ensureState() {
    auto& value = state();
    std::call_once(value.once, [&] {
        const double maximum = std::numeric_limits<double>::max();
        value.data.rectInfinite = {{-maximum / 2.0, -maximum / 2.0},
                                   {maximum, maximum}};
        constexpr std::array<std::string_view, 13> names{
            "kCGColorBlack", "kCGColorWhite", "kCGColorSpaceSRGB",
            "kCGColorSpaceExtendedLinearSRGB",
            "kCGColorSpaceExtendedLinearDisplayP3",
            "kCGColorSpaceDisplayP3", "kCGColorSpaceGenericLab",
            "kCGColorSpaceGenericRGB", "kCGColorSpaceExtendedSRGB",
            "kCGColorSpaceGenericCMYK", "kCGColorSpaceGenericGray",
            "kCGColorSpaceGenericGrayGamma2_2",
            "kCGColorSpaceLinearGray"};
        value.ready = true;
        for (size_t index = 0; index < names.size(); ++index) {
            value.data.stringSlots[index] =
                win32CoreFoundationCreateString(names[index], true);
            value.ready = value.ready && value.data.stringSlots[index] != 0;
        }
    });
    return value.ready ? core::Status::ok() :
        core::Status::error(core::StatusCode::ResourceExhausted,
                            "CoreGraphics data-symbol allocation failed");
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

core::Status unsupportedCoreGraphics(std::string_view symbol) {
    return core::Status::error(
        core::StatusCode::Unsupported,
        "Win32 CoreGraphics semantic backend is not implemented for " +
            std::string(symbol));
}

}  // namespace

bool isWin32CoreGraphicsInstallName(std::string_view installName) {
    return installName == "@rpath/MT.framework/MT" ||
           installName == "MT" ||
           installName == "/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics" ||
           installName == "/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics";
}

bool isWin32SwiftCoreGraphicsOverlayInstallName(
    std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "libswiftCoreGraphics.dylib";
}

Win32CoreGraphicsRuntimeData win32CoreGraphicsRuntimeData() noexcept {
    if (!ensureState()) return {};
    return {reinterpret_cast<uint64_t>(&state().data), sizeof(state().data)};
}

core::Status resolveWin32CoreGraphicsProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    guestAddress = 0;
    handled = true;
    auto status = ensureState();
    if (!status) return status;
    const auto symbol = bareSymbol(symbolName);
    auto& data = state().data;
    if (symbol == "CGAffineTransformIdentity") guestAddress = reinterpret_cast<uint64_t>(&data.identity);
    else if (symbol == "CGPointZero") guestAddress = reinterpret_cast<uint64_t>(&data.pointZero);
    else if (symbol == "CGRectInfinite") guestAddress = reinterpret_cast<uint64_t>(&data.rectInfinite);
    else if (symbol == "kCGColorBlack") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[0]);
    else if (symbol == "kCGColorWhite") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[1]);
    else if (symbol == "kCGColorSpaceSRGB") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[2]);
    else if (symbol == "kCGColorSpaceExtendedLinearSRGB") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[3]);
    else if (symbol == "kCGColorSpaceExtendedLinearDisplayP3") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[4]);
    else if (symbol == "kCGColorSpaceDisplayP3") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[5]);
    else if (symbol == "kCGColorSpaceGenericLab") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[6]);
    else if (symbol == "kCGColorSpaceGenericRGB") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[7]);
    else if (symbol == "kCGColorSpaceExtendedSRGB") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[8]);
    else if (symbol == "kCGColorSpaceGenericCMYK") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[9]);
    else if (symbol == "kCGColorSpaceGenericGray") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[10]);
    else if (symbol == "kCGColorSpaceGenericGrayGamma2_2") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[11]);
    else if (symbol == "kCGColorSpaceLinearGray") guestAddress = reinterpret_cast<uint64_t>(&data.stringSlots[12]);
    else handled = false;
    return core::Status::ok();
}

core::Status bindWin32CoreGraphicsProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    auto status = resolveWin32CoreGraphicsProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;

    const std::string symbol(bareSymbol(symbolName));
    if (symbol.starts_with("$s")) {
        handled = true;
        return bindWin32ProviderCall("MT", symbolName, bridge,
            [symbol](auto&) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "Swift CoreGraphics overlay symbol is not implemented on Win32: " +
                        symbol);
            }, guestAddress);
    }
    if (!supported(symbol)) {
        if (!std::string_view(symbol).starts_with("CG")) {
            handled = false;
            guestAddress = 0;
            return core::Status::ok();
        }
        handled = true;
        return bindWin32ProviderCall("MT", symbolName, bridge,
            [symbol](auto&) { return unsupportedCoreGraphics(symbol); },
            guestAddress);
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
