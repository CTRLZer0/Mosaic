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
    // Nonzero when the implementation came from imp_implementationWithBlock.
    // Guest code cannot execute the host libobjc2 block trampoline directly,
    // so dispatch invokes the copied guest block through the translated bridge.
    uint64_t blockImplementation = 0;
    // True when this method is a synthetic handle for a selector serviced by
    // the Windows Foundation/AppKit compatibility dispatch rather than a
    // compiled guest method. dispatchSelector names the selector whose native
    // behavior the synthetic method represents, so method swizzling can move
    // that behavior to another selector.
    bool hostDispatch = false;
    uint64_t dispatchSelector = 0;
    // True for the published return-zero/return-self placeholder stubs added
    // by win32FoundationPrepareHostClass (manual dispatch owns those selectors).
    bool hostStub = false;
    uint64_t hostFallbackImplementation = 0;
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
