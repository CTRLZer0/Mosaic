// Mosaic - Win32 translated CoreGraphics/MT provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreGraphicsProvider.h"

#if defined(_WIN32)
#include "Win32ProviderBridge.h"
#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderMemory.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

#include <mosaic/appkit/SceneGraphicsContext.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

namespace mosaic::runtime::detail {
namespace {
constexpr uint64_t kMainDisplay = 1;
constexpr uint64_t kColorSpaceRGB = 0x4347535000000001ULL;
constexpr uint64_t kColorSpaceGray = 0x4347535000000002ULL;
constexpr uint64_t kColorSpaceCMYK = 0x4347535000000003ULL;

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
        // kCGColorBlack/kCGColorWhite are CGColorRef constants; the remaining
        // slots are CFStringRef color-space names.
        value.data.stringSlots[0] =
            appkit::createSceneGraphicsColor(0.0, 0.0, 0.0, 1.0);
        value.data.stringSlots[1] =
            appkit::createSceneGraphicsColor(1.0, 1.0, 1.0, 1.0);
        value.ready = value.ready && value.data.stringSlots[0] != 0 &&
                      value.data.stringSlots[1] != 0;
        for (size_t index = 2; index < names.size(); ++index) {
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

double vectorDouble(const exec::AArch64GuestServiceCallFrame& frame,
                    size_t index) {
    double value = 0.0;
    std::memcpy(&value, &frame.vectors[index][0], sizeof(value));
    return value;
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

// Reads component/point/rect arrays from guest stack/heap memory. The
// translated provider frame's region table is authoritative; the host range
// fallback covers Win32 guest heap pages mapped at their own address.
const uint8_t* readableBytes(const exec::AArch64GuestServiceCallFrame& frame,
                             uint64_t address, size_t length) {
    if (address == 0 || length == 0) return nullptr;
    if (const auto* bytes = readableGuestBytes(frame, address, length)) {
        return bytes;
    }
    MEMORY_BASIC_INFORMATION info{};
    if (address > (std::numeric_limits<uint64_t>::max)() - length) return nullptr;
    if (VirtualQuery(reinterpret_cast<const void*>(address), &info,
                     sizeof(info)) == 0 ||
        info.State != MEM_COMMIT) {
        return nullptr;
    }
    const DWORD baseProtect = info.Protect & 0xFFu;
    if (baseProtect == PAGE_NOACCESS || baseProtect == PAGE_GUARD ||
        baseProtect == PAGE_EXECUTE) {
        return nullptr;
    }
    return reinterpret_cast<const uint8_t*>(address);
}

bool readDoubles(const exec::AArch64GuestServiceCallFrame& frame,
                 uint64_t address, double* out, size_t count) {
    if (count == 0) return true;
    const auto* bytes =
        readableBytes(frame, address, count * sizeof(double));
    if (bytes == nullptr) return false;
    std::memcpy(out, bytes, count * sizeof(double));
    return true;
}

bool readColor(uint64_t token, double components[4]) {
    return appkit::getSceneGraphicsColorComponents(token, components);
}

uint64_t colorSpaceFromName(uint64_t nameToken) {
    const auto& slots = state().data.stringSlots;
    if (nameToken == slots[9]) return kColorSpaceCMYK;
    if (nameToken == slots[10] || nameToken == slots[11] ||
        nameToken == slots[12]) {
        return kColorSpaceGray;
    }
    return kColorSpaceRGB;
}

core::Status bindWin32CoreGraphicsFunction(
    std::string_view symbolName, std::string_view symbol,
    exec::AArch64HostCallBridge& bridge, uint64_t& guestAddress) {
    return bindWin32ProviderCall(
        "MT", symbolName, bridge,
        [symbol = std::string(symbol)](auto& frame) -> core::Status {
            const uint64_t arg0 = frame.generalPurpose[0];
            const auto arg = [&](size_t index) -> uint64_t {
                return index < frame.generalPurpose.size()
                    ? frame.generalPurpose[index] : 0;
            };
            const auto vec = [&](size_t index) { return vectorDouble(frame, index); };
            const auto done = [&](uint64_t result = 0) {
                frame.generalPurpose[0] = result;
                return core::Status::ok();
            };
            const auto doneDouble = [&](double value) {
                setVectorDouble(frame, 0, value);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            };

            // ---- CGColor -------------------------------------------------
            if (symbol == "CGColorCreateGenericRGB" ||
                symbol == "CGColorCreateSRGB") {
                return done(appkit::createSceneGraphicsColor(
                    vec(0), vec(1), vec(2), vec(3)));
            }
            if (symbol == "CGColorCreateGenericGray") {
                const double gray = vec(0);
                return done(appkit::createSceneGraphicsColor(
                    gray, gray, gray, vec(1)));
            }
            if (symbol == "CGColorCreateGenericCMYK") {
                const double c = vec(0), m = vec(1), y = vec(2), k = vec(3);
                const double alpha = vec(4);
                return done(appkit::createSceneGraphicsColor(
                    (1.0 - c) * (1.0 - k), (1.0 - m) * (1.0 - k),
                    (1.0 - y) * (1.0 - k), alpha));
            }
            if (symbol == "CGColorCreate") {
                double components[4] = {0.0, 0.0, 0.0, 1.0};
                if (!readDoubles(frame, arg(1), components, 4)) {
                    components[3] = 1.0;
                }
                return done(appkit::createSceneGraphicsColor(
                    components[0], components[1], components[2],
                    components[3]));
            }
            if (symbol == "CGColorRetain") return done(arg0);
            if (symbol == "CGColorRelease") {
                appkit::releaseSceneGraphicsColor(arg0);
                return done();
            }
            if (symbol == "CGColorGetAlpha") {
                double components[4] = {0.0, 0.0, 0.0, 1.0};
                if (!readColor(arg0, components)) components[3] = 1.0;
                return doneDouble(components[3]);
            }
            if (symbol == "CGColorGetNumberOfComponents") {
                double components[4]{};
                return done(readColor(arg0, components) ? 4ULL : 0ULL);
            }
            if (symbol == "CGColorGetComponents") return done(0);
            if (symbol == "CGColorEqualToColor") {
                double left[4]{};
                double right[4]{};
                const bool valid = readColor(arg0, left) &&
                                   readColor(arg(1), right);
                return done(valid && left[0] == right[0] &&
                                    left[1] == right[1] &&
                                    left[2] == right[2] &&
                                    left[3] == right[3]
                                ? 1ULL : 0ULL);
            }
            if (symbol == "CGColorSpaceCreateDeviceRGB") {
                return done(kColorSpaceRGB);
            }
            if (symbol == "CGColorSpaceCreateDeviceGray") {
                return done(kColorSpaceGray);
            }
            if (symbol == "CGColorSpaceCreateDeviceCMYK") {
                return done(kColorSpaceCMYK);
            }
            if (symbol == "CGColorSpaceCreateWithName") {
                return done(colorSpaceFromName(arg0));
            }
            if (symbol == "CGColorSpaceRetain") return done(arg0);
            if (symbol == "CGColorSpaceRelease") return done();
            if (symbol == "CGColorSpaceGetModel") {
                const int64_t model = arg0 == kColorSpaceGray ? 0
                    : arg0 == kColorSpaceCMYK ? 2 : 1;
                return done(static_cast<uint64_t>(model));
            }
            if (symbol == "CGColorSpaceGetNumberOfComponents") {
                return done(arg0 == kColorSpaceGray ? 1ULL
                            : arg0 == kColorSpaceCMYK ? 4ULL : 3ULL);
            }

            // ---- CGContext state ----------------------------------------
            if (symbol == "CGContextRetain") return done(arg0);
            if (symbol == "CGContextRelease") {
                appkit::releaseSceneGraphicsContext(arg0);
                return done();
            }
            if (symbol == "CGContextSaveGState") {
                appkit::saveSceneGraphicsState(arg0);
                return done();
            }
            if (symbol == "CGContextRestoreGState") {
                appkit::restoreSceneGraphicsState(arg0);
                return done();
            }
            if (symbol == "CGContextSetRGBFillColor") {
                appkit::setSceneGraphicsFillColor(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextSetRGBStrokeColor") {
                appkit::setSceneGraphicsStrokeColor(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextSetGrayFillColor") {
                const double gray = vec(0);
                appkit::setSceneGraphicsFillColor(
                    arg0, gray, gray, gray, vec(1));
                return done();
            }
            if (symbol == "CGContextSetGrayStrokeColor") {
                const double gray = vec(0);
                appkit::setSceneGraphicsStrokeColor(
                    arg0, gray, gray, gray, vec(1));
                return done();
            }
            if (symbol == "CGContextSetFillColorWithColor" ||
                symbol == "CGContextSetStrokeColorWithColor") {
                double components[4] = {0.0, 0.0, 0.0, 1.0};
                if (readColor(arg(1), components)) {
                    if (symbol == "CGContextSetFillColorWithColor") {
                        appkit::setSceneGraphicsFillColor(
                            arg0, components[0], components[1],
                            components[2], components[3]);
                    } else {
                        appkit::setSceneGraphicsStrokeColor(
                            arg0, components[0], components[1],
                            components[2], components[3]);
                    }
                }
                return done();
            }
            if (symbol == "CGContextSetFillColor" ||
                symbol == "CGContextSetStrokeColor") {
                double components[4] = {0.0, 0.0, 0.0, 1.0};
                if (readDoubles(frame, arg(1), components, 4)) {
                    if (symbol == "CGContextSetFillColor") {
                        appkit::setSceneGraphicsFillColor(
                            arg0, components[0], components[1],
                            components[2], components[3]);
                    } else {
                        appkit::setSceneGraphicsStrokeColor(
                            arg0, components[0], components[1],
                            components[2], components[3]);
                    }
                }
                return done();
            }
            if (symbol == "CGContextSetAlpha") {
                appkit::setSceneGraphicsAlpha(arg0, vec(0));
                return done();
            }
            if (symbol == "CGContextSetLineWidth") {
                appkit::setSceneGraphicsLineWidth(arg0, vec(0));
                return done();
            }
            if (symbol == "CGContextTranslateCTM") {
                appkit::translateSceneGraphics(arg0, vec(0), vec(1));
                return done();
            }
            if (symbol == "CGContextScaleCTM") {
                appkit::scaleSceneGraphics(arg0, vec(0), vec(1));
                return done();
            }
            if (symbol == "CGContextRotateCTM") {
                appkit::rotateSceneGraphics(arg0, vec(0));
                return done();
            }
            if (symbol == "CGContextConcatCTM") {
                appkit::concatenateSceneGraphicsTransform(
                    arg0, vec(0), vec(1), vec(2), vec(3), vec(4), vec(5));
                return done();
            }
            if (symbol == "CGContextSetCTM") {
                appkit::setSceneGraphicsTransform(
                    arg0, vec(0), vec(1), vec(2), vec(3), vec(4), vec(5));
                return done();
            }
            if (symbol == "CGContextGetCTM") {
                double a = 1.0, b = 0.0, c = 0.0, d = 1.0, tx = 0.0, ty = 0.0;
                appkit::getSceneGraphicsTransform(arg0, a, b, c, d, tx, ty);
                setVectorDouble(frame, 0, a);
                setVectorDouble(frame, 1, b);
                setVectorDouble(frame, 2, c);
                setVectorDouble(frame, 3, d);
                setVectorDouble(frame, 4, tx);
                setVectorDouble(frame, 5, ty);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }

            // ---- CGContext paths ---------------------------------------
            if (symbol == "CGContextBeginPath") {
                appkit::beginSceneGraphicsPath(arg0);
                return done();
            }
            if (symbol == "CGContextMoveToPoint") {
                appkit::moveSceneGraphicsPathTo(arg0, vec(0), vec(1));
                return done();
            }
            if (symbol == "CGContextAddLineToPoint") {
                appkit::addSceneGraphicsLineTo(arg0, vec(0), vec(1));
                return done();
            }
            if (symbol == "CGContextAddLines") {
                const uint64_t points = arg(1);
                const uint64_t count = std::min<uint64_t>(arg(2), 4096);
                const auto* bytes = readableBytes(
                    frame, points, static_cast<size_t>(count) * 2U * sizeof(double));
                if (bytes != nullptr) {
                    for (uint64_t index = 0; index < count; ++index) {
                        double x = 0.0, y = 0.0;
                        std::memcpy(&x, bytes + index * 16U, 8);
                        std::memcpy(&y, bytes + index * 16U + 8U, 8);
                        appkit::addSceneGraphicsLineTo(arg0, x, y);
                    }
                }
                return done();
            }
            if (symbol == "CGContextAddQuadCurveToPoint") {
                appkit::addSceneGraphicsQuadTo(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextAddCurveToPoint") {
                appkit::addSceneGraphicsCurveTo(
                    arg0, vec(0), vec(1), vec(2), vec(3), vec(4), vec(5));
                return done();
            }
            if (symbol == "CGContextAddRect") {
                appkit::addSceneGraphicsRect(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextAddRects") {
                const uint64_t rects = arg(1);
                const uint64_t count = std::min<uint64_t>(arg(2), 4096);
                const auto* bytes = readableBytes(
                    frame, rects, static_cast<size_t>(count) * 4U * sizeof(double));
                if (bytes != nullptr) {
                    for (uint64_t index = 0; index < count; ++index) {
                        double values[4]{};
                        std::memcpy(values, bytes + index * 32U, 32);
                        appkit::addSceneGraphicsRect(
                            arg0, values[0], values[1], values[2], values[3]);
                    }
                }
                return done();
            }
            if (symbol == "CGContextAddEllipseInRect") {
                appkit::addSceneGraphicsEllipse(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextAddArc") {
                const bool clockwise = arg(1) != 0;
                const double cx = vec(0);
                const double cy = vec(1);
                const double radius = vec(2);
                const double start = vec(3);
                const double end = vec(4);
                double delta = end - start;
                if (clockwise && delta > 0.0) delta -= 2.0 * 3.14159265358979323846;
                if (!clockwise && delta < 0.0) delta += 2.0 * 3.14159265358979323846;
                const int steps = std::clamp(
                    static_cast<int>(std::ceil(
                        std::abs(delta) * std::max(1.0, radius) * 0.5)),
                    8, 256);
                for (int step = 0; step <= steps; ++step) {
                    const double angle = start + delta * step / steps;
                    appkit::addSceneGraphicsLineTo(
                        arg0, cx + radius * std::cos(angle),
                        cy + radius * std::sin(angle));
                }
                return done();
            }
            if (symbol == "CGContextAddArcToPoint") {
                appkit::addSceneGraphicsLineTo(arg0, vec(0), vec(1));
                return done();
            }
            if (symbol == "CGContextClosePath") {
                appkit::closeSceneGraphicsPath(arg0);
                return done();
            }
            if (symbol == "CGContextFillPath") {
                appkit::fillSceneGraphicsPath(arg0, false);
                return done();
            }
            if (symbol == "CGContextEOFillPath") {
                appkit::fillSceneGraphicsPath(arg0, true);
                return done();
            }
            if (symbol == "CGContextStrokePath") {
                appkit::strokeSceneGraphicsPath(arg0);
                return done();
            }
            if (symbol == "CGContextFillRect") {
                appkit::fillSceneGraphicsRect(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextStrokeRect") {
                appkit::strokeSceneGraphicsRect(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextStrokeRectWithWidth") {
                appkit::setSceneGraphicsLineWidth(arg0, vec(4));
                appkit::strokeSceneGraphicsRect(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextFillEllipseInRect") {
                appkit::fillSceneGraphicsEllipse(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextStrokeEllipseInRect") {
                appkit::strokeSceneGraphicsEllipse(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextDrawPath") {
                const uint64_t mode = arg(1);
                if (mode == 0) {
                    appkit::fillSceneGraphicsPath(arg0, false);
                } else if (mode == 1) {
                    appkit::fillSceneGraphicsPath(arg0, true);
                } else {
                    appkit::strokeSceneGraphicsPath(arg0);
                }
                return done();
            }
            if (symbol == "CGContextClearRect") {
                // Clearing a rectangle would require erasing previously
                // recorded shapes; guest custom views normally repaint their
                // full bounds from a cleared shape list.
                return done();
            }
            if (symbol == "CGContextAddPath") {
                appkit::addSceneGraphicsPathRef(arg0, arg(1));
                return done();
            }
            if (symbol == "CGContextCopyPath") {
                const auto path = appkit::copySceneGraphicsPath(arg0);
                const auto handle = appkit::createSceneGraphicsPath();
                appkit::assignSceneGraphicsPath(handle, path);
                return done(handle);
            }
            if (symbol == "CGContextClipToRect") {
                appkit::clipSceneGraphicsRect(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGContextClipToRects") {
                const uint64_t rects = arg(1);
                const uint64_t count = arg(2);
                if (rects != 0 && count <= 4096) {
                    std::vector<double> values(static_cast<size_t>(count) * 4U);
                    if (readDoubles(frame, rects, values.data(),
                                    static_cast<size_t>(count) * 4U)) {
                        for (size_t index = 0; index < count; ++index) {
                            appkit::clipSceneGraphicsRect(
                                arg0, values[index * 4 + 0],
                                values[index * 4 + 1], values[index * 4 + 2],
                                values[index * 4 + 3]);
                        }
                    }
                }
                return done();
            }
            if (symbol == "CGContextResetClip") {
                appkit::resetSceneGraphicsClip(arg0);
                return done();
            }
            if (symbol == "CGContextClip" || symbol == "CGContextEOClip" ||
                symbol == "CGContextSetLineCap" ||
                symbol == "CGContextSetLineJoin" ||
                symbol == "CGContextSetMiterLimit" ||
                symbol == "CGContextSetFlatness" ||
                symbol == "CGContextSetShouldAntialias" ||
                symbol == "CGContextSetAllowsAntialiasing" ||
                symbol == "CGContextSetShouldSmoothFonts" ||
                symbol == "CGContextSetAllowsFontSmoothing" ||
                symbol == "CGContextSetAllowsFontSubpixelPositioning" ||
                symbol == "CGContextSetShouldSubpixelPositionFonts" ||
                symbol == "CGContextSetShouldSubpixelQuantizeFonts" ||
                symbol == "CGContextSetInterpolationQuality" ||
                symbol == "CGContextSetRenderingIntent" ||
                symbol == "CGContextSetBlendMode" ||
                symbol == "CGContextSetTextDrawingMode" ||
                symbol == "CGContextSetTextMatrix" ||
                symbol == "CGContextSetTextPosition" ||
                symbol == "CGContextSetCharacterSpacing" ||
                symbol == "CGContextSetFont" ||
                symbol == "CGContextSetFontSize" ||
                symbol == "CGContextSetFillColorSpace" ||
                symbol == "CGContextSetStrokeColorSpace" ||
                symbol == "CGContextSetPatternPhase" ||
                symbol == "CGContextSetShadow" ||
                symbol == "CGContextSetShadowWithColor" ||
                symbol == "CGContextFlush" ||
                symbol == "CGContextSynchronize" ||
                symbol == "CGContextBeginTransparencyLayer" ||
                symbol == "CGContextBeginTransparencyLayerWithRect" ||
                symbol == "CGContextEndTransparencyLayer") {
                return done();
            }

            // ---- CGPath --------------------------------------------------
            if (symbol == "CGPathCreateMutable") {
                return done(appkit::createSceneGraphicsPath());
            }
            if (symbol == "CGPathCreateCopy" ||
                symbol == "CGPathCreateMutableCopy") {
                mosaic::graphics::ScenePath path;
                if (!appkit::scenePathCopy(arg0, path)) {
                    return done(appkit::createSceneGraphicsPath());
                }
                const auto handle = appkit::createSceneGraphicsPath();
                appkit::assignSceneGraphicsPath(handle, path);
                return done(handle);
            }
            if (symbol == "CGPathRetain") return done(arg0);
            if (symbol == "CGPathRelease") {
                appkit::releaseSceneGraphicsPath(arg0);
                return done();
            }
            if (symbol == "CGPathMoveToPoint") {
                appkit::scenePathMoveTo(arg0, vec(0), vec(1));
                return done();
            }
            if (symbol == "CGPathAddLineToPoint") {
                appkit::scenePathAddLineTo(arg0, vec(0), vec(1));
                return done();
            }
            if (symbol == "CGPathAddQuadCurveToPoint") {
                appkit::scenePathAddQuadTo(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGPathAddCurveToPoint") {
                appkit::scenePathAddCurveTo(
                    arg0, vec(0), vec(1), vec(2), vec(3), vec(4), vec(5));
                return done();
            }
            if (symbol == "CGPathAddRect") {
                appkit::scenePathAddRect(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGPathAddEllipseInRect") {
                appkit::scenePathAddEllipse(
                    arg0, vec(0), vec(1), vec(2), vec(3));
                return done();
            }
            if (symbol == "CGPathAddArc") {
                const bool clockwise = arg(2) != 0;
                const double cx = vec(0);
                const double cy = vec(1);
                const double radius = vec(2);
                const double start = vec(3);
                const double end = vec(4);
                double delta = end - start;
                if (clockwise && delta > 0.0) delta -= 2.0 * 3.14159265358979323846;
                if (!clockwise && delta < 0.0) delta += 2.0 * 3.14159265358979323846;
                const int steps = std::clamp(
                    static_cast<int>(std::ceil(
                        std::abs(delta) * std::max(1.0, radius) * 0.5)),
                    8, 256);
                for (int step = 0; step <= steps; ++step) {
                    const double angle = start + delta * step / steps;
                    if (step == 0) {
                        appkit::scenePathMoveTo(
                            arg0, cx + radius * std::cos(angle),
                            cy + radius * std::sin(angle));
                    } else {
                        appkit::scenePathAddLineTo(
                            arg0, cx + radius * std::cos(angle),
                            cy + radius * std::sin(angle));
                    }
                }
                return done();
            }
            if (symbol == "CGPathAddArcToPoint") {
                appkit::scenePathAddLineTo(arg0, vec(0), vec(1));
                return done();
            }
            if (symbol == "CGPathCloseSubpath") {
                appkit::scenePathClose(arg0);
                return done();
            }
            if (symbol == "CGPathIsEmpty") {
                return done(appkit::sceneGraphicsPathIsEmpty(arg0) ? 1ULL : 0ULL);
            }
            if (symbol == "CGPathGetBoundingBox" ||
                symbol == "CGPathGetPathBoundingBox") {
                setVectorDouble(frame, 0, 0.0);
                setVectorDouble(frame, 1, 0.0);
                setVectorDouble(frame, 2, 0.0);
                setVectorDouble(frame, 3, 0.0);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "CGPathApply") {
                return done();
            }
            return unsupportedCoreGraphics(symbol);
        },
        guestAddress);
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
        return bindWin32CoreGraphicsFunction(symbolName, symbol, bridge,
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
