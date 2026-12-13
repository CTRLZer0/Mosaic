// Mosaic — Win32 AppKit compatibility runtime contract.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/objc/RuntimeBridge.h>

#include <array>
#include <cstring>

#include "../TestSupport.h"

namespace {
void setVectorDouble(mosaic::exec::AArch64GuestServiceCallFrame& frame,
                     size_t index, double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    frame.vectors[index][0] = bits;
}
}

int main() {
    mosaic::appkit::AppKitCompat appKit;
    const auto status = appKit.initializeRuntime();
    require(static_cast<bool>(status), status.message);
    require(appKit.presentationBackend() ==
                mosaic::appkit::PresentationBackend::Win32,
            "Windows AppKit selects the Win32 presentation backend");

    const auto windowClass =
        appKit.symbolAddressFor("_OBJC_CLASS_$_NSWindow");
    require(windowClass.has_value() && *windowClass != 0,
            "NSWindow compatibility class token is exported");

    uint64_t window = 0;
    require(appKit.allocateCompatibilityObject(*windowClass, window) && window != 0,
            "objc_alloc creates a Win32 NSWindow compatibility object");

    mosaic::exec::AArch64GuestServiceCallFrame frame;
    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] = mosaic::objc::internSelector("init");
    bool handled = false;
    const auto dispatch = appKit.dispatchCompatibilityMessage(frame, handled);
    require(static_cast<bool>(dispatch), dispatch.message);
    require(handled, "Win32 AppKit handles NSWindow init");
    require(frame.generalPurpose[0] == window,
            "NSWindow init returns the compatibility object");

    setVectorDouble(frame, 0, 0.0);
    setVectorDouble(frame, 1, 0.0);
    setVectorDouble(frame, 2, 640.0);
    setVectorDouble(frame, 3, 360.0);
    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] = mosaic::objc::internSelector(
        "initWithContentRect:styleMask:backing:defer:");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSWindow creates a Win32 host surface");

    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] = mosaic::objc::internSelector("contentView");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSWindow contentView is translated");
    const uint64_t contentView = frame.generalPurpose[0];
    require(contentView != 0 && contentView != window,
            "contentView is a real NSView object, not an HWND token");

    const auto textFieldClass = appKit.symbolAddressFor("_OBJC_CLASS_$_NSTextField");
    require(textFieldClass.has_value(), "NSTextField compatibility class is exported");
    uint64_t label = 0;
    require(appKit.allocateCompatibilityObject(*textFieldClass, label),
            "NSTextField object is allocated");
    frame = {};
    setVectorDouble(frame, 0, 32.0);
    setVectorDouble(frame, 1, 220.0);
    setVectorDouble(frame, 2, 420.0);
    setVectorDouble(frame, 3, 32.0);
    frame.generalPurpose[0] = label;
    frame.generalPurpose[1] = mosaic::objc::internSelector("initWithFrame:");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSTextField initWithFrame creates a Win32 STATIC control");

    frame.generalPurpose[0] = contentView;
    frame.generalPurpose[1] = mosaic::objc::internSelector("addSubview:");
    frame.generalPurpose[2] = label;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "contentView attaches NSTextField as a child control");

    frame = {};
    frame.generalPurpose[0] = label;
    frame.generalPurpose[1] = mosaic::objc::internSelector("setStringValue:");
    frame.generalPurpose[2] = 0;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSTextField dispatches text-field selectors instead of NSView selectors");

    const auto screenClass = appKit.symbolAddressFor("_OBJC_CLASS_$_NSScreen");
    require(screenClass.has_value() && *screenClass != 0,
            "NSScreen compatibility class is exported");
    frame = {};
    frame.generalPurpose[0] = *screenClass;
    frame.generalPurpose[1] = mosaic::objc::internSelector("mainScreen");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSScreen mainScreen returns the shared screen");
    const uint64_t screen = frame.generalPurpose[0];
    require(screen != 0, "NSScreen mainScreen returns a compatibility object");
    frame = {};
    frame.generalPurpose[0] = screen;
    frame.generalPurpose[1] = mosaic::objc::internSelector("frame");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSScreen frame is translated");
    double screenWidth = 0.0;
    std::memcpy(&screenWidth, &frame.vectors[2][0], sizeof(screenWidth));
    require(screenWidth > 0.0, "NSScreen frame exposes a positive width");

    const auto colorClass = appKit.symbolAddressFor("_OBJC_CLASS_$_NSColor");
    require(colorClass.has_value() && *colorClass != 0,
            "NSColor compatibility class is exported");
    frame = {};
    frame.generalPurpose[0] = *colorClass;
    frame.generalPurpose[1] = mosaic::objc::internSelector("blackColor");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSColor blackColor is translated");
    require(frame.generalPurpose[0] != 0, "NSColor blackColor returns an object");

    const auto fontClass = appKit.symbolAddressFor("_OBJC_CLASS_$_NSFont");
    require(fontClass.has_value() && *fontClass != 0,
            "NSFont compatibility class is exported");
    frame = {};
    setVectorDouble(frame, 0, 24.0);
    frame.generalPurpose[0] = *fontClass;
    frame.generalPurpose[1] = mosaic::objc::internSelector("systemFontOfSize:");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSFont systemFontOfSize: is translated");
    require(frame.generalPurpose[0] != 0, "NSFont systemFontOfSize: returns an object");

    const auto attributedClass =
        appKit.symbolAddressFor("_OBJC_CLASS_$_NSMutableAttributedString");
    require(attributedClass.has_value() && *attributedClass != 0,
            "NSMutableAttributedString compatibility class is exported");
    uint64_t attributed = 0;
    require(appKit.allocateCompatibilityObject(*attributedClass, attributed),
            "NSMutableAttributedString object is allocated");
    frame = {};
    frame.generalPurpose[0] = attributed;
    frame.generalPurpose[1] = mosaic::objc::internSelector("initWithString:");
    frame.generalPurpose[2] = 0;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSMutableAttributedString initWithString: is translated");
    frame = {};
    frame.generalPurpose[0] = attributed;
    frame.generalPurpose[1] = mosaic::objc::internSelector("length");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSMutableAttributedString length is translated");
    require(frame.generalPurpose[0] == 0,
            "NSMutableAttributedString length matches the stored text");

    const auto buttonClass = appKit.symbolAddressFor("_OBJC_CLASS_$_NSButton");
    require(buttonClass.has_value(), "NSButton compatibility class is exported");
    uint64_t button = 0;
    require(appKit.allocateCompatibilityObject(*buttonClass, button),
            "NSButton object is allocated");
    frame = {};
    setVectorDouble(frame, 0, 32.0);
    setVectorDouble(frame, 1, 150.0);
    setVectorDouble(frame, 2, 220.0);
    setVectorDouble(frame, 3, 40.0);
    frame.generalPurpose[0] = button;
    frame.generalPurpose[1] = mosaic::objc::internSelector("initWithFrame:");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSButton initWithFrame creates a Win32 BUTTON control");

    frame.generalPurpose[0] = contentView;
    frame.generalPurpose[1] = mosaic::objc::internSelector("addSubview:");
    frame.generalPurpose[2] = button;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "contentView attaches NSButton as a child control");
    require(appKit.attachedViewCount() >= 2,
            "Win32 presenter tracks the attached AppKit view hierarchy");

    const auto alertClass = appKit.symbolAddressFor("_OBJC_CLASS_$_NSAlert");
    require(alertClass.has_value() && *alertClass != 0,
            "NSAlert compatibility class token is exported");
    uint64_t alert = 0;
    require(appKit.allocateCompatibilityObject(*alertClass, alert) && alert != 0,
            "objc_alloc creates a Win32 NSAlert compatibility object");
    frame = {};
    frame.generalPurpose[0] = alert;
    frame.generalPurpose[1] = mosaic::objc::internSelector("runModal");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSAlert runModal is translated");
    require(frame.generalPurpose[0] == 1000,
            "NSAlert runModal returns NSAlertFirstButtonReturn");

    const auto pixelFormatClass = appKit.symbolAddressFor("_OBJC_CLASS_$_NSOpenGLPixelFormat");
    const auto openGLContextClass = appKit.symbolAddressFor("_OBJC_CLASS_$_NSOpenGLContext");
    require(pixelFormatClass.has_value() && *pixelFormatClass != 0,
            "NSOpenGLPixelFormat compatibility class is exported");
    require(openGLContextClass.has_value() && *openGLContextClass != 0,
            "NSOpenGLContext compatibility class is exported");

    uint64_t pixelFormat = 0;
    require(appKit.allocateCompatibilityObject(*pixelFormatClass, pixelFormat),
            "NSOpenGLPixelFormat object is allocated");
    std::array<uint32_t, 5> pixelAttributes{
        8u, 24u, 12u, 16u, 0u,
    };
    int32_t openGLValue = -7;
    std::array<mosaic::exec::AArch64GuestMemoryRegion, 2> glMemory{{
        {reinterpret_cast<uint64_t>(pixelAttributes.data()),
         reinterpret_cast<uint8_t*>(pixelAttributes.data()), sizeof(pixelAttributes),
         mosaic::exec::GuestMemoryAccess::Read},
        {reinterpret_cast<uint64_t>(&openGLValue), reinterpret_cast<uint8_t*>(&openGLValue),
         sizeof(openGLValue), mosaic::exec::GuestMemoryAccess::Read |
                              mosaic::exec::GuestMemoryAccess::Write},
    }};
    frame = {};
    frame.memory = glMemory;
    frame.generalPurpose[0] = pixelFormat;
    frame.generalPurpose[1] = mosaic::objc::internSelector("initWithAttributes:");
    frame.generalPurpose[2] = reinterpret_cast<uint64_t>(pixelAttributes.data());
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSOpenGLPixelFormat parses guest attributes");

    frame = {};
    frame.memory = glMemory;
    frame.generalPurpose[0] = pixelFormat;
    frame.generalPurpose[1] = mosaic::objc::internSelector(
        "getValues:forAttribute:forVirtualScreen:");
    frame.generalPurpose[2] = reinterpret_cast<uint64_t>(&openGLValue);
    frame.generalPurpose[3] = 8;
    frame.generalPurpose[4] = 0;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSOpenGLPixelFormat getValues is translated");
    require(openGLValue == 32,
            "NSOpenGLPixelFormat preserves Mosaic's minimum 32-bit color contract");

    frame = {};
    frame.generalPurpose[0] = pixelFormat;
    frame.generalPurpose[1] = mosaic::objc::internSelector("numberOfVirtualScreens");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSOpenGLPixelFormat numberOfVirtualScreens is translated");
    require(frame.generalPurpose[0] == 1,
            "NSOpenGLPixelFormat exposes one virtual screen");
    uint64_t openGLContext = 0;
    require(appKit.allocateCompatibilityObject(*openGLContextClass, openGLContext),
            "NSOpenGLContext object is allocated");
    frame = {};
    frame.generalPurpose[0] = openGLContext;
    frame.generalPurpose[1] = mosaic::objc::internSelector("initWithFormat:shareContext:");
    frame.generalPurpose[2] = pixelFormat;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSOpenGLContext initWithFormat is translated");
    require(frame.generalPurpose[0] == openGLContext,
            "NSOpenGLContext init returns the compatibility object");

    frame = {};
    frame.generalPurpose[0] = openGLContext;
    frame.generalPurpose[1] = mosaic::objc::internSelector("pixelFormat");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSOpenGLContext pixelFormat is translated");
    require(frame.generalPurpose[0] == pixelFormat,
            "NSOpenGLContext preserves its pixel format token");

    frame = {};
    frame.generalPurpose[0] = openGLContext;
    frame.generalPurpose[1] = mosaic::objc::internSelector("setView:");
    frame.generalPurpose[2] = contentView;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSOpenGLContext setView is translated");
    frame = {};
    frame.memory = glMemory;
    openGLValue = -9;
    frame.generalPurpose[0] = openGLContext;
    frame.generalPurpose[1] = mosaic::objc::internSelector("getValues:forParameter:");
    frame.generalPurpose[2] = reinterpret_cast<uint64_t>(&openGLValue);
    frame.generalPurpose[3] = 314;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSOpenGLContext HasDrawable parameter is translated");
    require(openGLValue == 1,
            "NSOpenGLContext HasDrawable tracks the semantic view binding");

    openGLValue = 0x12345678;
    frame.generalPurpose[3] = 0x7fffffff;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "unknown NSOpenGLContext parameters remain semantic no-ops");
    require(openGLValue == 0x12345678,
            "unknown NSOpenGLContext parameters do not fabricate guest output");

    frame = {};
    frame.generalPurpose[0] = openGLContext;
    frame.generalPurpose[1] = mosaic::objc::internSelector("currentVirtualScreen");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSOpenGLContext currentVirtualScreen is translated");
    require(frame.generalPurpose[0] == 0,
            "NSOpenGLContext exposes virtual screen zero");

    uint64_t invalid = 0;
    require(!appKit.allocateCompatibilityObject(0xdeadbeefULL, invalid),
            "unknown AppKit class tokens are rejected");
    return 0;
}
