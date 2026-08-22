#include <mosaic/foundation/FoundationOverlay.h>

#include <set>

#include <mosaic/core/Log.h>
#include <mosaic/objc/RuntimeBridge.h>

namespace mosaic::foundation {

namespace {

std::set<std::string>& overrideRegistry() {
    static std::set<std::string> registry;
    return registry;
}

}  // namespace

void FoundationOverlay::apply() {
    core::logMessage(core::LogLevel::Info, "foundation",
                     "overlay applied on top of native Foundation");
}

bool FoundationOverlay::hasOverride(std::string_view className) {
    if (!objc::hasNativeClass(className)) {
        return false;
    }
    return overrideRegistry().count(std::string(className)) > 0;
}

}  // namespace mosaic::foundation
