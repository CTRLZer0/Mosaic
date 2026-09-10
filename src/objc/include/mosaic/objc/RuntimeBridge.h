#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::objc {

struct ObjectiveCMethodResolution {
    uint64_t implementation = 0;
    uint64_t ownerClass = 0;
    std::string typeEncoding;
    bool classMethod = false;
};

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

uint64_t internSelector(std::string_view selectorName);
std::string_view selectorName(uint64_t selector);
std::optional<uint64_t> classAddress(std::string_view className);
std::optional<uint64_t> superclassAddress(uint64_t classAddress);
std::optional<ObjectiveCMethodResolution> resolveMethod(
    uint64_t classAddress, uint64_t selector, bool classMethod);

void initializeRuntimeBridge();
bool hasNativeClass(std::string_view className);
void* nativeClass(std::string_view className);
void* nativeMetaClass(std::string_view className);
core::Status prepareImage(loader::MappedImage& image, ObjectiveCImageInfo& out);
core::Status registerImage(const loader::MappedImage& image, ObjectiveCImageInfo& info);

}  // namespace mosaic::objc
