#pragma once

#if defined(__APPLE__)

#include <string_view>

#import <objc/runtime.h>

namespace mosaic::legacy32::detail {

Class resolveAppleUIKit32CompatClass(std::string_view className);
Class resolveAppleUIKit32CompatMetaClass(std::string_view className);

}  // namespace mosaic::legacy32::detail

#endif
