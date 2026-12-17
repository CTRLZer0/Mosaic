// Mosaic — Win32 AppKit compatibility runtime contract.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/appkit/SceneGraphicsContext.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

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

    const auto windowControllerClass =
        appKit.symbolAddressFor("_OBJC_CLASS_$_NSWindowController");
    require(windowControllerClass.has_value() && *windowControllerClass != 0,
            "NSWindowController compatibility class is exported");
    uint64_t windowController = 0;
    require(appKit.allocateCompatibilityObject(*windowControllerClass, windowController),
            "NSWindowController object is allocated");
    frame = {};
    frame.generalPurpose[0] = windowController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("init");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == windowController,
            "NSWindowController init returns the compatibility object");
    frame = {};
    frame.generalPurpose[0] = windowController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("initWithWindowNibName:owner:");
    frame.generalPurpose[2] = 0;
    frame.generalPurpose[3] = 0x1234;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == windowController,
            "NSWindowController nib initializer returns the compatibility object");
    frame = {};
    frame.generalPurpose[0] = windowController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("owner");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0x1234,
            "NSWindowController preserves its nib owner");
    frame = {};
    frame.generalPurpose[0] = windowController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("window");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] != 0,
            "NSWindowController window lazily creates a host window before showWindow:");
    const uint64_t lazyWindow = frame.generalPurpose[0];
    frame = {};
    frame.generalPurpose[0] = windowController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("showWindow:");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSWindowController showWindow: is handled");
    frame = {};
    frame.generalPurpose[0] = windowController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("window");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == lazyWindow,
            "NSWindowController showWindow: reuses the lazily created host window");

    const auto viewControllerClass =
        appKit.symbolAddressFor("_OBJC_CLASS_$_NSViewController");
    require(viewControllerClass.has_value() && *viewControllerClass != 0,
            "NSViewController compatibility class is exported");
    uint64_t viewController = 0;
    require(appKit.allocateCompatibilityObject(*viewControllerClass, viewController),
            "NSViewController object is allocated");
    frame = {};
    frame.generalPurpose[0] = viewController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("initWithNibName:bundle:");
    frame.generalPurpose[2] = 0;
    frame.generalPurpose[3] = 0;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == viewController,
            "NSViewController nib initializer returns the compatibility object");
    frame = {};
    frame.generalPurpose[0] = viewController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("view");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] != 0,
            "NSViewController view lazily creates a compatibility NSView");
    const uint64_t viewControllerView = frame.generalPurpose[0];
    frame = {};
    frame.generalPurpose[0] = viewController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("setTitle:");
    frame.generalPurpose[2] = 0x4321;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSViewController setTitle is handled");
    frame = {};
    frame.generalPurpose[0] = viewController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("title");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0x4321,
            "NSViewController preserves its title");
    frame = {};
    frame.generalPurpose[0] = viewController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("setRepresentedObject:");
    frame.generalPurpose[2] = 0x8765;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSViewController setRepresentedObject is handled");
    frame = {};
    frame.generalPurpose[0] = viewController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("representedObject");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0x8765,
            "NSViewController preserves its represented object");

    frame = {};
    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] = mosaic::objc::internSelector("setContentViewController:");
    frame.generalPurpose[2] = viewController;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSWindow setContentViewController is handled");
    frame = {};
    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] = mosaic::objc::internSelector("contentViewController");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == viewController,
            "NSWindow preserves its content view controller");
    frame = {};
    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] = mosaic::objc::internSelector("contentView");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == viewControllerView,
            "NSWindow contentView follows its content view controller view");

    uint64_t lazyViewController = 0;
    require(appKit.allocateCompatibilityObject(*viewControllerClass,
                                               lazyViewController),
            "lazy NSViewController object is allocated");
    frame = {};
    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] =
        mosaic::objc::internSelector("setContentViewController:");
    frame.generalPurpose[2] = lazyViewController;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSWindow setContentViewController lazily loads the controller view");
    frame = {};
    frame.generalPurpose[0] = lazyViewController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("view");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] != 0,
            "NSViewController view lazily creates a compatibility NSView");
    const uint64_t lazyControllerView = frame.generalPurpose[0];
    frame = {};
    frame.generalPurpose[0] = lazyViewController;
    frame.generalPurpose[1] = mosaic::objc::internSelector("view");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == lazyControllerView,
            "NSViewController view preserves its lazy-loaded view identity");
    frame = {};
    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] = mosaic::objc::internSelector("contentView");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == lazyControllerView,
            "NSWindow contentView returns the lazy-loaded contentViewController view");
    frame = {};
    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] = mosaic::objc::internSelector("setRestorable:");
    frame.generalPurpose[2] = 0;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSWindow setRestorable is handled");
    frame = {};
    frame.generalPurpose[0] = window;
    frame.generalPurpose[1] = mosaic::objc::internSelector("isRestorable");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0,
            "NSWindow preserves its restorable state");
    frame = {};
    frame.generalPurpose[0] = contentView;
    frame.generalPurpose[1] = mosaic::objc::internSelector(
        "setTranslatesAutoresizingMaskIntoConstraints:");
    frame.generalPurpose[2] = 0;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSView setTranslatesAutoresizingMaskIntoConstraints is handled");
    frame = {};
    frame.generalPurpose[0] = contentView;
    frame.generalPurpose[1] = mosaic::objc::internSelector(
        "translatesAutoresizingMaskIntoConstraints");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0,
            "NSView preserves translatesAutoresizingMaskIntoConstraints");
    frame = {};
    frame.generalPurpose[0] = contentView;
    frame.generalPurpose[1] = mosaic::objc::internSelector("setAlphaValue:");
    setVectorDouble(frame, 0, 0.5);
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSView setAlphaValue is handled");
    frame = {};
    frame.generalPurpose[0] = contentView;
    frame.generalPurpose[1] = mosaic::objc::internSelector("alphaValue");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSView alphaValue is translated");
    double alphaValue = 0.0;
    std::memcpy(&alphaValue, &frame.vectors[0][0], sizeof(alphaValue));
    require(alphaValue == 0.5, "NSView preserves its alpha value");
    frame = {};
    frame.generalPurpose[0] = contentView;
    frame.generalPurpose[1] = mosaic::objc::internSelector("hitTest:");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0,
            "NSView hitTest: returns nil");
    frame = {};
    frame.generalPurpose[0] = contentView;
    frame.generalPurpose[1] = mosaic::objc::internSelector("intrinsicContentSize");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSView intrinsicContentSize is translated");
    frame = {};
    frame.generalPurpose[0] = label;
    frame.generalPurpose[1] = mosaic::objc::internSelector("superview");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == contentView,
            "NSTextField tracks its superview");
    frame = {};
    frame.generalPurpose[0] = label;
    frame.generalPurpose[1] = mosaic::objc::internSelector("removeFromSuperview");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSView removeFromSuperview is handled");
    frame = {};
    frame.generalPurpose[0] = label;
    frame.generalPurpose[1] = mosaic::objc::internSelector("superview");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0,
            "NSView removeFromSuperview detaches its superview");

    const auto applicationClass =
        appKit.symbolAddressFor("_OBJC_CLASS_$_NSApplication");
    require(applicationClass.has_value() && *applicationClass != 0,
            "NSApplication compatibility class is exported");
    frame = {};
    frame.generalPurpose[0] = *applicationClass;
    frame.generalPurpose[1] = mosaic::objc::internSelector("sharedApplication");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSApplication sharedApplication is handled");
    const uint64_t application = frame.generalPurpose[0];
    require(application != 0, "NSApplication sharedApplication returns an object");
    frame = {};
    frame.generalPurpose[0] = application;
    frame.generalPurpose[1] = mosaic::objc::internSelector("finishLaunching");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSApplication finishLaunching is handled");
    frame = {};
    frame.generalPurpose[0] = application;
    frame.generalPurpose[1] = mosaic::objc::internSelector("isRunning");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 1,
            "NSApplication isRunning reports a running application");
    frame = {};
    frame.generalPurpose[0] = application;
    frame.generalPurpose[1] = mosaic::objc::internSelector(
        "nextEventMatchingMask:untilDate:inMode:dequeue:");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0,
            "NSApplication nextEventMatchingMask returns no queued event");

    const auto factoryButtonClass =
        appKit.symbolAddressFor("_OBJC_CLASS_$_NSButton");
    require(factoryButtonClass.has_value() && *factoryButtonClass != 0,
            "NSButton compatibility class is exported");
    const uint64_t testAction =
        mosaic::objc::internSelector("mosaicButtonAction:");
    frame = {};
    frame.generalPurpose[0] = *factoryButtonClass;
    frame.generalPurpose[1] = mosaic::objc::internSelector(
        "buttonWithTitle:target:action:");
    frame.generalPurpose[2] = 0;
    frame.generalPurpose[3] = contentView;
    frame.generalPurpose[4] = testAction;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSButton factory method is handled");
    const uint64_t factoryButton = frame.generalPurpose[0];
    require(factoryButton != 0, "NSButton factory returns a compatibility object");
    frame = {};
    frame.generalPurpose[0] = factoryButton;
    frame.generalPurpose[1] = mosaic::objc::internSelector("target");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == contentView,
            "NSButton preserves its target");
    frame = {};
    frame.generalPurpose[0] = factoryButton;
    frame.generalPurpose[1] = mosaic::objc::internSelector("action");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == testAction,
            "NSButton preserves its action selector");
    frame = {};
    frame.generalPurpose[0] = factoryButton;
    frame.generalPurpose[1] = mosaic::objc::internSelector("setEnabled:");
    frame.generalPurpose[2] = 0;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSButton setEnabled: is handled");
    frame = {};
    frame.generalPurpose[0] = factoryButton;
    frame.generalPurpose[1] = mosaic::objc::internSelector("isEnabled");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0,
            "NSButton isEnabled reflects setEnabled:");
    frame = {};
    frame.generalPurpose[0] = factoryButton;
    frame.generalPurpose[1] = mosaic::objc::internSelector("performClick:");
    frame.generalPurpose[2] = 0;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled &&
                frame.generalPurpose[0] == 0,
            "NSButton performClick: dispatches asynchronously-safe action");

    // drawRect: bridge: setNeedsDisplay: invokes guest drawRect: with the view
    // frame in vector registers while a current NSGraphicsContext/CGContext
    // pair is installed.
    void* drawViewClassRaw = nullptr;
    auto drawViewClassStatus = mosaic::objc::ensureWindowsHostClass(
        "MosaicTestDrawView", "NSView", drawViewClassRaw);
    require(static_cast<bool>(drawViewClassStatus) && drawViewClassRaw != nullptr,
            "test NSView subclass is available");
    const uint64_t drawViewClass =
        reinterpret_cast<uint64_t>(drawViewClassRaw);
    uint64_t drawView = 0;
    require(appKit.allocateCompatibilityObject(drawViewClass, drawView) &&
                drawView != 0,
            "test NSView subclass instance is allocated");
    frame = {};
    setVectorDouble(frame, 0, 0.0);
    setVectorDouble(frame, 1, 0.0);
    setVectorDouble(frame, 2, 100.0);
    setVectorDouble(frame, 3, 50.0);
    frame.generalPurpose[0] = drawView;
    frame.generalPurpose[1] = mosaic::objc::internSelector("initWithFrame:");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "test NSView initWithFrame: is handled");
    const uint64_t drawRectSelector =
        mosaic::objc::internSelector("drawRect:");
    bool drawMethodAdded = false;
    auto drawMethodStatus = mosaic::objc::addWindowsGuestMethod(
        drawViewClassRaw, drawRectSelector, 0x1000ULL,
        "v@:{CGRect={CGPoint=dd}{CGSize=dd}}", drawMethodAdded);
    require(static_cast<bool>(drawMethodStatus) && drawMethodAdded,
            "drawRect: guest method is registered on the test view class");
    const auto nsGraphicsContextClass =
        appKit.symbolAddressFor("_OBJC_CLASS_$_NSGraphicsContext");
    require(nsGraphicsContextClass.has_value() &&
                *nsGraphicsContextClass != 0,
            "NSGraphicsContext compatibility class is exported");
    uint64_t invokedDrawFunction = 0;
    uint32_t invokedVectorCount = 0;
    double invokedRect[4] = {0.0, 0.0, 0.0, 0.0};
    uint64_t drawContextToken = 0;
    uint64_t drawCGContext = 0;
    appKit.setGuestFunctionVectorInvoker(
        [&](uint64_t function, const std::array<uint64_t, 8>& arguments,
            size_t argumentCount,
            const std::array<std::array<uint64_t, 2>, 8>& vectorArguments,
            size_t vectorArgumentCount, uint64_t& result) -> mosaic::core::Status {
            (void)arguments;
            (void)argumentCount;
            invokedDrawFunction = function;
            invokedVectorCount = static_cast<uint32_t>(vectorArgumentCount);
            for (size_t index = 0;
                 index < 4 && index < vectorArgumentCount; ++index) {
                std::memcpy(&invokedRect[index], &vectorArguments[index][0],
                            sizeof(double));
            }
            mosaic::exec::AArch64GuestServiceCallFrame query;
            query.generalPurpose[0] = *nsGraphicsContextClass;
            query.generalPurpose[1] =
                mosaic::objc::internSelector("currentContext");
            bool queryHandled = false;
            auto queryStatus =
                appKit.dispatchCompatibilityMessage(query, queryHandled);
            if (!queryStatus) return queryStatus;
            drawContextToken = query.generalPurpose[0];
            query = {};
            query.generalPurpose[0] = drawContextToken;
            query.generalPurpose[1] = mosaic::objc::internSelector("CGContext");
            queryHandled = false;
            queryStatus =
                appKit.dispatchCompatibilityMessage(query, queryHandled);
            if (!queryStatus) return queryStatus;
            drawCGContext = query.generalPurpose[0];
            if (drawCGContext != 0) {
                require(mosaic::appkit::currentSceneGraphicsContext() ==
                            drawCGContext,
                        "drawRect: installs the active scene graphics context");
                mosaic::appkit::setSceneGraphicsFillColor(drawCGContext, 0.0,
                                                          0.5, 1.0, 1.0);
                mosaic::appkit::fillSceneGraphicsRect(drawCGContext, 0.0, 0.0,
                                                      20.0, 10.0);
                mosaic::appkit::drawSceneGraphicsText(
                    drawCGContext, "Hello", 2.0, 2.0, 12.0, 0.1, 0.2, 0.3, 1.0);
            }
            result = 0;
            return mosaic::core::Status::ok();
        });
    frame = {};
    frame.generalPurpose[0] = drawView;
    frame.generalPurpose[1] = mosaic::objc::internSelector("setNeedsDisplay:");
    frame.generalPurpose[2] = 1;
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && handled,
            "NSView setNeedsDisplay: is handled");
    require(invokedDrawFunction == 0x1000ULL && invokedVectorCount == 4 &&
                invokedRect[2] == 100.0 && invokedRect[3] == 50.0,
            "setNeedsDisplay: invokes guest drawRect: with the view frame vectors");
    require(drawContextToken != 0 && drawCGContext != 0,
            "drawRect: runs with a current NSGraphicsContext and CGContext");
    require(mosaic::appkit::currentSceneGraphicsContext() == 0,
            "drawRect: restores the previous scene graphics context");
    appKit.setGuestFunctionVectorInvoker({});

    void* nonAppKitHostClass = nullptr;
    const auto hostClassStatus = mosaic::objc::ensureWindowsHostClass(
        "NSMosaicNonAppKitHostObject", "NSObject", nonAppKitHostClass);
    require(static_cast<bool>(hostClassStatus), hostClassStatus.message);
    require(nonAppKitHostClass != nullptr,
            "non-AppKit host class is available for super dispatch checks");
    void* nonAppKitObject =
        mosaic::objc::createWindowsHostObject(nonAppKitHostClass);
    require(nonAppKitObject != nullptr,
            "non-AppKit host object is available for super dispatch checks");
    const uint64_t nonAppKitToken =
        reinterpret_cast<uint64_t>(nonAppKitObject);
    frame = {};
    frame.generalPurpose[0] = nonAppKitToken;
    frame.generalPurpose[1] = mosaic::objc::internSelector(
        "unknownSelectorOutsideAppKit");
    handled = false;
    const auto superDispatch = appKit.dispatchCompatibilitySuperMessage(
        frame, reinterpret_cast<uint64_t>(nonAppKitHostClass), handled);
    require(static_cast<bool>(superDispatch), superDispatch.message);
    require(!handled,
            "super dispatch leaves unknown selectors on non-AppKit host classes unhandled");
    frame = {};
    frame.generalPurpose[0] = nonAppKitToken;
    frame.generalPurpose[1] = mosaic::objc::internSelector("init");
    handled = false;
    require(appKit.dispatchCompatibilityMessage(frame, handled) && !handled,
            "super dispatch does not register non-AppKit receivers with AppKit");

    // Shared scene graphics context state/path/color contracts used by the
    // CoreGraphics bridge.
    const auto graphicsContext =
        mosaic::appkit::createSceneGraphicsContext();
    require(graphicsContext != 0 &&
                mosaic::appkit::sceneGraphicsContextExists(graphicsContext),
            "scene graphics context is created");
    mosaic::appkit::setSceneGraphicsFillColor(graphicsContext, 1.0, 0.0,
                                              0.0, 1.0);
    mosaic::appkit::translateSceneGraphics(graphicsContext, 12.0, 34.0);
    mosaic::appkit::saveSceneGraphicsState(graphicsContext);
    mosaic::appkit::scaleSceneGraphics(graphicsContext, 2.0, 2.0);
    double a = 0.0, b = 0.0, c = 0.0, d = 0.0, tx = 0.0, ty = 0.0;
    mosaic::appkit::getSceneGraphicsTransform(graphicsContext, a, b, c, d, tx,
                                              ty);
    require(a == 2.0 && d == 2.0 && tx == 12.0 && ty == 34.0,
            "scene graphics transform concatenates translation and scale");
    mosaic::appkit::restoreSceneGraphicsState(graphicsContext);
    mosaic::appkit::getSceneGraphicsTransform(graphicsContext, a, b, c, d, tx,
                                              ty);
    require(a == 1.0 && d == 1.0 && tx == 12.0 && ty == 34.0,
            "scene graphics restore pops saved transform state");
    mosaic::appkit::clipSceneGraphicsRect(graphicsContext, 1.0, 2.0, 30.0,
                                          40.0);
    double clipRect[4]{};
    require(mosaic::appkit::getSceneGraphicsClipRect(graphicsContext,
                                                      clipRect) &&
                clipRect[0] == 13.0 && clipRect[1] == 36.0 &&
                clipRect[2] == 30.0 && clipRect[3] == 40.0,
            "scene graphics clip transforms through the active CTM");
    mosaic::appkit::saveSceneGraphicsState(graphicsContext);
    mosaic::appkit::clipSceneGraphicsRect(graphicsContext, 0.0, 0.0, 5.0,
                                          5.0);
    require(mosaic::appkit::getSceneGraphicsClipRect(graphicsContext,
                                                      clipRect) &&
                clipRect[0] == 13.0 && clipRect[1] == 36.0 &&
                clipRect[2] == 4.0 && clipRect[3] == 3.0,
            "successive clips intersect in scene space");
    mosaic::appkit::restoreSceneGraphicsState(graphicsContext);
    require(mosaic::appkit::getSceneGraphicsClipRect(graphicsContext,
                                                      clipRect) &&
                clipRect[0] == 13.0 && clipRect[2] == 30.0,
            "scene graphics restore restores the previous clip");
    mosaic::appkit::resetSceneGraphicsClip(graphicsContext);
    require(!mosaic::appkit::getSceneGraphicsClipRect(graphicsContext,
                                                       clipRect),
            "scene graphics reset clears the active clip");
    mosaic::appkit::beginSceneGraphicsPath(graphicsContext);
    mosaic::appkit::addSceneGraphicsRect(graphicsContext, 1.0, 2.0, 30.0, 40.0);
    const auto copiedPath =
        mosaic::appkit::copySceneGraphicsPath(graphicsContext);
    require(copiedPath.commands.size() == 5,
            "scene graphics path records rectangle commands");
    const auto pathHandle = mosaic::appkit::createSceneGraphicsPath();
    mosaic::appkit::scenePathAddEllipse(pathHandle, 0.0, 0.0, 20.0, 10.0);
    mosaic::graphics::ScenePath pathCopy;
    require(mosaic::appkit::scenePathCopy(pathHandle, pathCopy) &&
                !pathCopy.empty(),
            "scene graphics path handles copy their commands");
    mosaic::appkit::scenePathMoveTo(pathHandle, 5.0, 5.0);
    mosaic::appkit::scenePathAddLineTo(pathHandle, 9.0, 5.0);
    mosaic::appkit::scenePathClose(pathHandle);
    require(!mosaic::appkit::sceneGraphicsPathIsEmpty(pathHandle),
            "scene graphics path is non-empty after edits");
    mosaic::appkit::releaseSceneGraphicsPath(pathHandle);
    const auto graphicsColor = mosaic::appkit::createSceneGraphicsColor(
        0.25, 0.5, 0.75, 0.5);
    double components[4]{};
    require(graphicsColor != 0 &&
                mosaic::appkit::getSceneGraphicsColorComponents(graphicsColor,
                                                                components) &&
                components[0] == 0.25 && components[1] == 0.5 &&
                components[2] == 0.75 && components[3] == 0.5,
            "scene graphics colors preserve RGBA components");
    mosaic::appkit::releaseSceneGraphicsColor(graphicsColor);
    mosaic::appkit::setCurrentSceneGraphicsContext(graphicsContext);
    require(mosaic::appkit::currentSceneGraphicsContext() == graphicsContext,
            "current scene graphics context round-trips");
    mosaic::appkit::setCurrentSceneGraphicsContext(0);
    mosaic::appkit::releaseSceneGraphicsContext(graphicsContext);

    uint64_t invalid = 0;
    require(!appKit.allocateCompatibilityObject(0xdeadbeefULL, invalid),
            "unknown AppKit class tokens are rejected");
    return 0;
}
