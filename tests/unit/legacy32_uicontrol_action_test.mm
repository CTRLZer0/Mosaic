/*
 * Mosaic — Legacy32 UIControl target/action contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "../../src/legacy32/src/AppleUIKit32Compat.h"

#import <Foundation/Foundation.h>
#import <objc/message.h>

#include <mosaic/appkit/UIKitPresenter.h>

#include <cassert>
#include <cstdint>
#include <cstring>

using namespace mosaic::legacy32::detail;

namespace {

void drainLifecycleQueue() {
    AppleUIKit32LifecycleRequest request;
    while (consumeAppleUIKit32CompatLifecycleRequest(request)) {
        releaseAppleUIKit32CompatLifecycleArgument(request.hostArgument);
        releaseAppleUIKit32CompatLifecycleArgument(request.hostArgument2);
    }
}

}  // namespace

int main() {
    @autoreleasepool {
        MosaicUIKitPresenterReset();
        drainLifecycleQueue();

        Class buttonClass = resolveAppleUIKit32CompatClass("UIButton");
        assert(buttonClass != Nil);
        using ButtonFactory = id (*)(id, SEL, int64_t);
        id button = reinterpret_cast<ButtonFactory>(objc_msgSend)(
            buttonClass, sel_registerName("buttonWithType:"), 1);
        assert(button != nil);
        NSObject* target = [[NSObject alloc] init];
        assert(target != nil);

        bindAppleUIKit32CompatGuestObject(
            reinterpret_cast<uintptr_t>((__bridge void*)button), 0x1000U);
        bindAppleUIKit32CompatGuestObject(
            reinterpret_cast<uintptr_t>((__bridge void*)target), 0x2000U);

        const SEL action = sel_registerName("pressed:");
        constexpr uint64_t kTouchUpInside = 1ULL << 6U;
        using AddTarget = void (*)(id, SEL, id, SEL, uint64_t);
        reinterpret_cast<AddTarget>(objc_msgSend)(
            button, sel_registerName("addTarget:action:forControlEvents:"),
            target, action, kTouchUpInside);

        const MosaicUIKitHandle handle = static_cast<MosaicUIKitHandle>(
            appleUIKit32CompatPresenterHandle(
                reinterpret_cast<uintptr_t>((__bridge void*)button)));
        assert(handle != 0U);
        MosaicUIKitPresenterDispatchPointerEvent(
            handle, MOSAIC_UIKIT_POINTER_ENDED, 10.0, 10.0, 1.0);

        AppleUIKit32LifecycleRequest request;
        assert(consumeAppleUIKit32CompatLifecycleRequest(request));
        assert(request.guestObject == 0x2000U);
        assert(request.selector == "pressed:");
        assert(request.hostArgument != 0U);
        releaseAppleUIKit32CompatLifecycleArgument(request.hostArgument);
        releaseAppleUIKit32CompatLifecycleArgument(request.hostArgument2);
        drainLifecycleQueue(); // touchesEnded:withEvent: for the sender.

        using RemoveTarget = void (*)(id, SEL, id, SEL, uint64_t);
        reinterpret_cast<RemoveTarget>(objc_msgSend)(
            button, sel_registerName("removeTarget:action:forControlEvents:"),
            target, action, kTouchUpInside);
        MosaicUIKitPresenterDispatchPointerEvent(
            handle, MOSAIC_UIKIT_POINTER_ENDED, 10.0, 10.0, 2.0);
        bool sawRemovedAction = false;
        while (consumeAppleUIKit32CompatLifecycleRequest(request)) {
            sawRemovedAction = sawRemovedAction ||
                (request.guestObject == 0x2000U && request.selector == "pressed:");
            releaseAppleUIKit32CompatLifecycleArgument(request.hostArgument);
            releaseAppleUIKit32CompatLifecycleArgument(request.hostArgument2);
        }
        assert(!sawRemovedAction);

        [target release];
        MosaicUIKitPresenterReset();
    }
    return 0;
}
