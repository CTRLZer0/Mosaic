#pragma once

#if defined(__APPLE__)

#include <cstdint>
#include <string>
#include <string_view>
#include <span>

#import <objc/runtime.h>

namespace mosaic::legacy32::detail {

struct AppleUIKit32LifecycleRequest {
    uint32_t guestObject = 0;
    std::string selector;
    uintptr_t hostArgument = 0;
    uintptr_t hostArgument2 = 0;
};

struct AppleUIKit32TableReloadRequest {
    uint32_t tableGuestObject = 0;
    uint32_t dataSourceGuestObject = 0;
};

struct AppleUIKit32BlockRequest {
    uint32_t guestBlock = 0;
    uint32_t guestArgument = 0;
};

Class resolveAppleUIKit32CompatClass(std::string_view className);
Class resolveAppleUIKit32CompatMetaClass(std::string_view className);
void bindAppleUIKit32CompatGuestObject(uintptr_t hostObject, uint32_t guestObject);
uint64_t appleUIKit32CompatPresenterHandle(uintptr_t hostObject);
bool installAppleUIKit32CompatGuestCallback(uintptr_t hostObject, std::string_view selector,
                                             size_t objectArgumentCount);
bool consumeAppleUIKit32CompatLifecycleRequest(AppleUIKit32LifecycleRequest& request);
bool consumeAppleUIKit32CompatBlockRequest(AppleUIKit32BlockRequest& request);
void releaseAppleUIKit32CompatLifecycleArgument(uintptr_t hostArgument);
void applyAppleUIKit32CompatImageToView(uintptr_t hostView, uintptr_t hostImage);
bool presentAppleUIKit32CompatBitmap(uintptr_t hostView, std::span<const uint8_t> bytes,
                                      uint32_t width, uint32_t height, uint32_t bytesPerRow,
                                      uint32_t pixelFormat);
void enqueueAppleUIKit32CompatTableReload(uintptr_t tableHostObject, uintptr_t dataSourceHostObject);
bool consumeAppleUIKit32CompatTableReloadRequest(AppleUIKit32TableReloadRequest& request);

}  // namespace mosaic::legacy32::detail

#endif
