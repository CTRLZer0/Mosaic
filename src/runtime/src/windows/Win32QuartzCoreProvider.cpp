// Mosaic — Win32 QuartzCore provider for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32QuartzCoreProvider.h"

#if defined(_WIN32)
#include <string_view>

#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

namespace mosaic::runtime::detail {
namespace {

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

core::Status ensureQuartzCoreClasses() {
    void* objectClass = nullptr;
    auto status = objc::ensureWindowsHostClass("NSObject", {}, objectClass);
    if (!status) return status;
    void* layerClass = nullptr;
    status = objc::ensureWindowsHostClass("CALayer", "NSObject", layerClass);
    if (!status) return status;
    void* metalLayerClass = nullptr;
    return objc::ensureWindowsHostClass(
        "CAMetalLayer", "CALayer", metalLayerClass);
}

}  // namespace
bool isWin32QuartzCoreInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "QuartzCore";
}

core::Status resolveWin32QuartzCoreProviderSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled) {
    guestAddress = 0;
    handled = true;
    auto status = ensureQuartzCoreClasses();
    if (!status) return status;

    const auto symbol = bareSymbol(symbolName);
    if (symbol == "OBJC_CLASS_$_CAMetalLayer") {
        guestAddress = reinterpret_cast<uint64_t>(objc::nativeClass("CAMetalLayer"));
    } else if (symbol == "OBJC_METACLASS_$_CAMetalLayer") {
        guestAddress = reinterpret_cast<uint64_t>(objc::nativeMetaClass("CAMetalLayer"));
    } else {
        handled = false;
    }
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail
#endif
