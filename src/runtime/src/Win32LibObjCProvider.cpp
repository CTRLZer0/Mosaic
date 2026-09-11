// Mosaic — Win32 adapter for Dependency Engine native libobjc routes.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibObjCProvider.h"

#if defined(_WIN32)

#include <string>
#include <utility>

#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/DarwinBridgeABI.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"
#include "Win32FoundationRuntime.h"

namespace mosaic::runtime::detail {
namespace {

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}
core::Status unsupportedObject(std::string_view symbol) {
    return core::Status::error(
        core::StatusCode::Unsupported,
        "libobjc provider received an object outside the Win32 host runtime: " +
            std::string(symbol));
}

}  // namespace
bool isWin32LibObjCInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "libobjc.A.dylib" || base == "libobjc.dylib";
}

core::Status bindWin32LibObjCProviderCall(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    const appkit::AppKitCompat& appKit,
    uint64_t& guestAddress,
    bool& handled) {
    handled = true;
    const auto symbol = bareSymbol(symbolName);

    constexpr std::string_view kClassPrefix = "OBJC_CLASS_$_";
    if (symbol.starts_with(kClassPrefix)) {
        if (void* cls = objc::nativeClass(symbol.substr(kClassPrefix.size())); cls != nullptr) {
            guestAddress = reinterpret_cast<uint64_t>(cls);
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }
    constexpr std::string_view kMetaClassPrefix = "OBJC_METACLASS_$_";
    if (symbol.starts_with(kMetaClassPrefix)) {
        if (void* cls = objc::nativeMetaClass(symbol.substr(kMetaClassPrefix.size())); cls != nullptr) {
            guestAddress = reinterpret_cast<uint64_t>(cls);
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (symbol == "objc_allocateClassPair") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            std::string name;
            auto status = readGuestCString(frame, frame.generalPurpose[1], name,
                                           "Objective-C class name");
            if (!status) return status;
            void* cls = nullptr;
            status = objc::allocateWindowsHostClass(
                reinterpret_cast<void*>(frame.generalPurpose[0]), name,
                static_cast<size_t>(frame.generalPurpose[2]), cls);
            frame.generalPurpose[0] = reinterpret_cast<uint64_t>(cls);
            return status;
        }, guestAddress);
    }
    if (symbol == "class_addMethod") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            std::string types;
            auto status = readGuestCString(frame, frame.generalPurpose[3], types,
                                           "Objective-C method type encoding");
            if (!status) return status;
            bool added = false;
            status = objc::addWindowsGuestMethod(
                reinterpret_cast<void*>(frame.generalPurpose[0]),
                frame.generalPurpose[1], frame.generalPurpose[2], types, added);
            frame.generalPurpose[0] = added ? 1U : 0U;
            return status;
        }, guestAddress);
    }
    if (symbol == "objc_registerClassPair") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            if (!objc::isWindowsHostClass(
                    reinterpret_cast<void*>(frame.generalPurpose[0]))) {
                return core::Status::error(core::StatusCode::InvalidArgument,
                                           "objc_registerClassPair class is not tracked");
            }
            objc::registerWindowsHostClass(
                reinterpret_cast<void*>(frame.generalPurpose[0]));
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_opt_class") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto&) {
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_alloc_init") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [&appKit](auto& frame) {
            const uint64_t classToken = frame.generalPurpose[0];
            uint64_t object = 0;
            if (!allocateWin32FoundationObject(classToken, object) &&
                !appKit.allocateCompatibilityObject(classToken, object)) {
                object = reinterpret_cast<uint64_t>(objc::createWindowsHostObject(
                    reinterpret_cast<void*>(classToken)));
            }
            if (object == 0) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "objc_alloc_init class is not a Win32 host class");
            }
            frame.generalPurpose[0] = object;
            frame.generalPurpose[1] = objc::internSelector("init");
            bool foundationHandled = false;
            auto status = dispatchWin32FoundationMessage(frame, foundationHandled);
            if (!status) return status;
            if (foundationHandled) {
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            bool compatibilityHandled = false;
            status = appKit.dispatchCompatibilityMessage(frame, compatibilityHandled);
            if (!status) return status;
            if (!compatibilityHandled) {
                if (const auto method = objc::resolveWindowsHostMethod(
                        object, frame.generalPurpose[1]); method.has_value()) {
                    frame.scratch16 = method->implementation;
                    return core::Status::ok();
                }
            }
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }, guestAddress, true);
    }
    if (symbol == "objc_retain" ||
        symbol == "objc_retainAutoreleasedReturnValue") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [symbol](auto& frame) {
            uint64_t result = 0;
            if (!objc::retainWindowsHostObject(frame.generalPurpose[0], result)) {
                return unsupportedObject(symbol);
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_claimAutoreleasedReturnValue") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            uint64_t result = 0;
            if (!objc::autoreleaseReturnWindowsHostObject(
                    frame.generalPurpose[0], result)) {
                return unsupportedObject("objc_claimAutoreleasedReturnValue");
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_retainAutorelease") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            uint64_t result = 0;
            if (!objc::retainAutoreleaseWindowsHostObject(
                    frame.generalPurpose[0], result)) {
                return unsupportedObject("objc_retainAutorelease");
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_autoreleaseReturnValue") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            uint64_t result = 0;
            if (!objc::autoreleaseReturnWindowsHostObject(
                    frame.generalPurpose[0], result)) {
                return unsupportedObject("objc_autoreleaseReturnValue");
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_release") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            if (!objc::releaseWindowsHostObject(frame.generalPurpose[0])) {
                return unsupportedObject("objc_release");
            }
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_enumerationMutation") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            if (!objc::handleWindowsEnumerationMutation(frame.generalPurpose[0])) {
                return unsupportedObject("objc_enumerationMutation");
            }
            return core::Status::ok();
        }, guestAddress);
    }
    handled = false;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
