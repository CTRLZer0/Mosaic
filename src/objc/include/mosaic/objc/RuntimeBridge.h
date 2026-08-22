#pragma once

#include <cstddef>
#include <string_view>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::objc {

struct ObjectiveCImageInfo {
    size_t selectorsRegistered = 0;
    size_t classesRegistered = 0;
    size_t categoriesRegistered = 0;
    size_t protocolsRegistered = 0;
    size_t protocolMethodsRegistered = 0;
    size_t methodsRegistered = 0;
    size_t ivarsRegistered = 0;
    size_t loadMethodsInvoked = 0;
};

void initializeRuntimeBridge();
bool hasNativeClass(std::string_view className);
void* nativeClass(std::string_view className);
core::Status prepareImage(loader::MappedImage& image, ObjectiveCImageInfo& out);
core::Status registerImage(const loader::MappedImage& image, ObjectiveCImageInfo& info);

}  // namespace mosaic::objc
