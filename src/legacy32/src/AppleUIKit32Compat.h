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
};

Class resolveAppleUIKit32CompatClass(std::string_view className);
Class resolveAppleUIKit32CompatMetaClass(std::string_view className);
void bindAppleUIKit32CompatGuestObject(uintptr_t hostObject, uint32_t guestObject);
bool consumeAppleUIKit32CompatLifecycleRequest(AppleUIKit32LifecycleRequest& request);

}  // namespace mosaic::legacy32::detail

#endif
