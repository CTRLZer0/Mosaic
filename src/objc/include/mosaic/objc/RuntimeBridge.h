#pragma once

#include <string_view>

namespace mosaic::objc {

void initializeRuntimeBridge();
bool hasNativeClass(std::string_view className);
void* nativeClass(std::string_view className);

}  // namespace mosaic::objc
