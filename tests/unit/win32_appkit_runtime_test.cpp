// Mosaic — Win32 AppKit compatibility runtime contract.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/objc/RuntimeBridge.h>

#include "TestSupport.h"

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

    uint64_t invalid = 0;
    require(!appKit.allocateCompatibilityObject(0xdeadbeefULL, invalid),
            "unknown AppKit class tokens are rejected");
    return 0;
}
