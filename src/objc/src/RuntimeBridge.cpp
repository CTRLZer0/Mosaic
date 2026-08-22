#include <mosaic/objc/RuntimeBridge.h>

#include <objc/runtime.h>

#include <mosaic/core/Log.h>
#include <mosaic/core/Status.h>

namespace mosaic::objc {

void initializeRuntimeBridge() {
    core::logMessage(core::LogLevel::Info, "objc", "native runtime bridge initialized");
}

bool hasNativeClass(std::string_view className) {
    return nativeClass(className) != nullptr;
}

void* nativeClass(std::string_view className) {
    const std::string name(className);
    return static_cast<void*>(objc_getClass(name.c_str()));
}

}  // namespace mosaic::objc
