#pragma once

#include <cstdint>
#include <string_view>

#if defined(__OBJC__)
#import <objc/runtime.h>
#else
using Class = struct objc_class*;
#endif

namespace mosaic::legacy32::detail {

void registerAppleUIKit32StructuralCompat();
Class resolveAppleUIKit32StructuralClass(std::string_view guestClassName);
Class resolveAppleUIKit32StructuralMetaClass(std::string_view guestClassName);
uintptr_t createAppleUIKit32TableIndexPath(uint32_t row, uint32_t section);
bool attachAppleUIKit32TableCell(uintptr_t tableHostObject, uintptr_t cellHostObject,
                                 uint32_t row, uint32_t section);

}  // namespace mosaic::legacy32::detail
