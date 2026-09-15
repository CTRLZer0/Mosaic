#pragma once

#if defined(__APPLE__)

#include <cstdint>
#include <string>
#include <string_view>

#import <objc/runtime.h>

namespace mosaic::legacy32::detail {

struct AppleUIKit32LifecycleRequest {
    uint32_t guestObject = 0;
    std::string selector;
    uintptr_t hostArgument = 0;
};

struct AppleUIKit32TableReloadRequest {
    uint32_t tableGuestObject = 0;
    uint32_t dataSourceGuestObject = 0;
};

Class resolveAppleUIKit32CompatClass(std::string_view className);
Class resolveAppleUIKit32CompatMetaClass(std::string_view className);
void bindAppleUIKit32CompatGuestObject(uintptr_t hostObject, uint32_t guestObject);
bool installAppleUIKit32CompatGuestCallback(uintptr_t hostObject, std::string_view selector,
                                             size_t objectArgumentCount);
bool consumeAppleUIKit32CompatLifecycleRequest(AppleUIKit32LifecycleRequest& request);
void applyAppleUIKit32CompatImageToView(uintptr_t hostView, uintptr_t hostImage);
void enqueueAppleUIKit32CompatTableReload(uintptr_t tableHostObject, uintptr_t dataSourceHostObject);
bool consumeAppleUIKit32CompatTableReloadRequest(AppleUIKit32TableReloadRequest& request);

}  // namespace mosaic::legacy32::detail

#endif
