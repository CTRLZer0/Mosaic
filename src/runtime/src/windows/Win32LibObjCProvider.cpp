// Mosaic — Win32 adapter for Dependency Engine native libobjc routes.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibObjCProvider.h"

#if defined(_WIN32)

#include <array>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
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

struct ProviderState {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, 4096> arena{};
    size_t offset = 32;
    std::unordered_map<std::string, uint64_t> strings;

    uint64_t cString(std::string_view text) {
        const std::string key(text);
        if (const auto found = strings.find(key); found != strings.end()) return found->second;
        if (text.size() + 1 > arena.size() - offset) return 0;
        auto* bytes = arena.data() + offset;
        std::memcpy(bytes, text.data(), text.size());
        bytes[text.size()] = 0;
        const uint64_t address = reinterpret_cast<uint64_t>(bytes);
        offset += text.size() + 1;
        strings.emplace(key, address);
        return address;
    }
};

ProviderState& providerState() {
    static ProviderState value;
    return value;
}

core::Status unsupportedObject(std::string_view symbol) {
    return core::Status::error(
        core::StatusCode::Unsupported,
        "libobjc provider received an object outside the Win32 host runtime: " +
            std::string(symbol));
}

uint64_t allocateProviderObject(const appkit::AppKitCompat& appKit,
                                uint64_t classToken) {
    uint64_t object = 0;
    if (allocateWin32FoundationObject(classToken, object)) return object;
    if (appKit.allocateCompatibilityObject(classToken, object)) return object;
    object = reinterpret_cast<uint64_t>(objc::createWindowsGuestObject(classToken));
    if (object != 0) return object;
    return reinterpret_cast<uint64_t>(
        objc::createWindowsHostObject(reinterpret_cast<void*>(classToken)));
}

core::Status dispatchInitializer(exec::AArch64GuestServiceCallFrame& frame,
                                 const appkit::AppKitCompat& appKit) {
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
                frame.generalPurpose[0], frame.generalPurpose[1]);
            method.has_value()) {
            frame.scratch16 = method->implementation;
            return core::Status::ok();
        }
    }
    frame.scratch16 = frame.linkRegister;
    return core::Status::ok();
}

}  // namespace

Win32LibObjCProviderData win32LibObjCProviderData() noexcept {
    auto& value = providerState();
    return {reinterpret_cast<uint64_t>(value.arena.data()), value.arena.size()};
}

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

    if (symbol == "_objc_empty_cache" || symbol == "objc_empty_cache") {
        guestAddress = reinterpret_cast<uint64_t>(providerState().arena.data());
        return core::Status::ok();
    }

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
    if (symbol == "objc_alloc_init" || symbol == "objc_opt_new") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [&appKit](auto& frame) {
            const uint64_t classToken = frame.generalPurpose[0];
            const uint64_t object = allocateProviderObject(appKit, classToken);
            if (object == 0) {
                std::string className;
                (void)objc::windowsRuntimeClassName(classToken, className);
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "objc_alloc_init class is not allocatable on Win32: " +
                    (className.empty() ? std::string("<unknown>") : className));
            }
            frame.generalPurpose[0] = object;
            return dispatchInitializer(frame, appKit);
        }, guestAddress, true);
    }
    if (symbol == "objc_alloc") {
        // Darwin's objc_alloc(cls) is the documented equivalent of
        // class_createInstance(cls, 0), so it shares objc_allocWithZone's
        // behaviour for a translated guest.
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [&appKit](auto& frame) {
            frame.generalPurpose[0] = allocateProviderObject(appKit, frame.generalPurpose[0]);
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_allocWithZone") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [&appKit](auto& frame) {
            frame.generalPurpose[0] = allocateProviderObject(appKit, frame.generalPurpose[0]);
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_opt_self" ||
        symbol == "objc_unsafeClaimAutoreleasedReturnValue") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto&) {
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_opt_isKindOfClass") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            frame.generalPurpose[0] = objc::windowsHostObjectIsKindOfClass(
                frame.generalPurpose[0], frame.generalPurpose[1]) ? 1U : 0U;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_retainAutoreleaseReturnValue") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            frame.generalPurpose[0] = objc::retainAutoreleaseReturnWindowsObject(
                frame.generalPurpose[0]);
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_storeStrong") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t location = frame.generalPurpose[0];
            if (location != 0 && writableGuestBytes(frame, location, sizeof(uint64_t)) == nullptr) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "objc_storeStrong location is unmapped");
            }
            objc::storeWindowsStrongObject(location, frame.generalPurpose[1]);
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_storeWeak") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t location = frame.generalPurpose[0];
            if (location != 0 && writableGuestBytes(frame, location, sizeof(uint64_t)) == nullptr) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "objc_storeWeak location is unmapped");
            }
            uint64_t result = 0;
            objc::storeWindowsWeakObject(location, frame.generalPurpose[1], result);
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_loadWeakRetained") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t location = frame.generalPurpose[0];
            if (location != 0 && readableGuestBytes(frame, location, sizeof(uint64_t)) == nullptr) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "objc_loadWeakRetained location is unmapped");
            }
            uint64_t result = 0;
            objc::loadWindowsWeakObject(location, result);
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_destroyWeak") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t location = frame.generalPurpose[0];
            if (location != 0 && writableGuestBytes(frame, location, sizeof(uint64_t)) == nullptr) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "objc_destroyWeak location is unmapped");
            }
            objc::destroyWindowsWeakObject(location);
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_setProperty_nonatomic_copy") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            if (!objc::setWindowsHostPropertyNonatomicCopy(
                    frame.generalPurpose[0], frame.generalPurpose[1],
                    frame.generalPurpose[2], static_cast<ptrdiff_t>(frame.generalPurpose[3]))) {
                return unsupportedObject("objc_setProperty_nonatomic_copy");
            }
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "_objc_personality_v0" || symbol == "__objc_personality_v0") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            // _URC_CONTINUE_UNWIND: no ObjC handler installed on this frame.
            frame.generalPurpose[0] = 8;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_autoreleasePoolPush") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            frame.generalPurpose[0] = objc::pushWindowsAutoreleasePool();
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_autoreleasePoolPop") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            objc::popWindowsAutoreleasePool(frame.generalPurpose[0]);
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_autorelease") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            uint64_t result = 0;
            if (!objc::autoreleaseWindowsHostObject(frame.generalPurpose[0], result))
                return unsupportedObject("objc_autorelease");
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "class_getSuperclass") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            uint64_t result = 0;
            if (objc::windowsHostClassSuperclass(frame.generalPurpose[0], result)) {
                frame.generalPurpose[0] = result;
                return core::Status::ok();
            }
            const auto guest = objc::superclassAddress(frame.generalPurpose[0]);
            frame.generalPurpose[0] = guest.value_or(0);
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "object_getClass") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            uint64_t result = 0;
            if (objc::windowsHostObjectClass(frame.generalPurpose[0], result)) {
                frame.generalPurpose[0] = result;
                return core::Status::ok();
            }
            const auto* bytes = readableGuestBytes(frame, frame.generalPurpose[0], sizeof(uint64_t));
            if (bytes == nullptr) return unsupportedObject("object_getClass");
            std::memcpy(&result, bytes, sizeof(result));
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "object_getClassName") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            uint64_t cls = 0;
            if (!objc::windowsHostObjectClass(frame.generalPurpose[0], cls)) {
                const auto* bytes = readableGuestBytes(frame, frame.generalPurpose[0], sizeof(uint64_t));
                if (bytes == nullptr) return unsupportedObject("object_getClassName");
                std::memcpy(&cls, bytes, sizeof(cls));
            }
            std::string name;
            if (!objc::windowsRuntimeClassName(cls, name))
                return unsupportedObject("object_getClassName");
            auto& state = providerState();
            std::lock_guard lock(state.mutex);
            frame.generalPurpose[0] = state.cString(name);
            return frame.generalPurpose[0] != 0 ? core::Status::ok()
                : core::Status::error(core::StatusCode::InternalError,
                                      "libobjc provider string arena exhausted");
        }, guestAddress);
    }
    if (symbol == "objc_setAssociatedObject") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            if (!objc::setWindowsAssociatedObject(
                    frame.generalPurpose[0], frame.generalPurpose[1],
                    frame.generalPurpose[2], frame.generalPurpose[3]))
                return unsupportedObject("objc_setAssociatedObject");
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_getProperty") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            uint64_t result = 0;
            if (!objc::getWindowsHostProperty(
                    frame.generalPurpose[0], frame.generalPurpose[1],
                    static_cast<ptrdiff_t>(frame.generalPurpose[2]),
                    frame.generalPurpose[3] != 0, result))
                return unsupportedObject("objc_getProperty");
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_setProperty_atomic_copy") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            if (!objc::setWindowsHostPropertyAtomicCopy(
                    frame.generalPurpose[0], frame.generalPurpose[1],
                    frame.generalPurpose[2], static_cast<ptrdiff_t>(frame.generalPurpose[3])))
                return unsupportedObject("objc_setProperty_atomic_copy");
            return core::Status::ok();
        }, guestAddress);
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
    if (objc::isWindowsObjCRuntimeSymbol(symbol)) {
        // The Swift runtime imports the libobjc introspection surface directly.
        // libobjc2 owns the implementation; the bridge marshals guest strings
        // through the provider arena because libobjc2's own tables are
        // host-only.
        const std::string runtimeSymbol(symbol);
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [runtimeSymbol](exec::AArch64GuestServiceCallFrame& frame) {
                std::string argument;
                if (objc::windowsObjCRuntimeSymbolTakesString(runtimeSymbol)) {
                    auto status = readGuestCString(
                        frame, frame.generalPurpose[0], argument,
                        "Objective-C runtime name");
                    if (!status) return status;
                }
                std::string result;
                auto status = objc::dispatchWindowsObjCRuntimeSymbol(
                    runtimeSymbol, frame, argument, result);
                if (!status) return status;
                if (objc::windowsObjCRuntimeSymbolReturnsString(runtimeSymbol)) {
                    frame.generalPurpose[0] = providerState().cString(result);
                }
                return core::Status::ok();
            }, guestAddress);
    }
    handled = false;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
