// Mosaic — Win32 adapter for Dependency Engine native libobjc routes.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibObjCProvider.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/DarwinBridgeABI.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"
#include "Win32FoundationRuntime.h"
#include "Win32LibSystemProvider.h"

namespace mosaic::runtime::detail {
namespace {

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

// Length of the first Objective-C type encoding in a method signature string.
size_t objcTypeEncodingTokenLength(std::string_view encoding) {
    size_t index = 0;
    while (index < encoding.size() &&
           (encoding[index] == 'r' || encoding[index] == 'n' ||
            encoding[index] == 'N' || encoding[index] == 'o' ||
            encoding[index] == 'O' || encoding[index] == 'R' ||
            encoding[index] == 'V')) {
        ++index;
    }
    if (index >= encoding.size()) return encoding.size();
    const char type = encoding[index];
    if (type == '{' || type == '(' || type == '[') {
        const char open = type;
        const char close = type == '{' ? '}' : (type == '(' ? ')' : ']');
        int depth = 0;
        bool quoted = false;
        for (; index < encoding.size(); ++index) {
            const char ch = encoding[index];
            if (ch == '"') {
                quoted = !quoted;
                continue;
            }
            if (quoted) continue;
            if (ch == open) {
                ++depth;
            } else if (ch == close) {
                if (--depth == 0) {
                    ++index;
                    break;
                }
            }
        }
        return index;
    }
    if (type == '@') {
        ++index;
        if (index < encoding.size() && encoding[index] == '"') {
            ++index;
            while (index < encoding.size() && encoding[index] != '"') ++index;
            if (index < encoding.size()) ++index;
        } else if (index < encoding.size() && encoding[index] == '?') {
            ++index;
        }
        return index;
    }
    if (type == '^') {
        ++index;
        return index + objcTypeEncodingTokenLength(encoding.substr(index));
    }
    return index + 1;
}

std::string objcMethodReturnTypeEncoding(uint64_t method) {
    std::string encoding = objc::windowsMethodGetTypeEncoding(method);
    if (encoding.empty()) return {};
    const size_t length = objcTypeEncodingTokenLength(encoding);
    if (length < encoding.size()) encoding.resize(length);
    return encoding;
}

struct ClassEnumeration {
    std::vector<uint64_t> classes;
    std::string prefix;
    size_t next = 0;
    uint64_t conformingTo = 0;
    uint64_t subclassing = 0;
};

struct ProviderState {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, 65536> arena{};
    size_t offset = 32;
    std::unordered_map<std::string, uint64_t> strings;
    std::unordered_map<uint64_t, ClassEnumeration> enumerations;
    std::unordered_map<uint64_t, int32_t> classVersions;
    std::unordered_map<uint64_t, uint64_t> methodDescriptions;
    uint64_t exceptionPreprocessor = 0;

    uint64_t allocateRaw(size_t size, size_t alignment = 16) {
        if (size == 0) size = 1;
        const size_t aligned = (offset + alignment - 1U) & ~(alignment - 1U);
        if (aligned > arena.size() || size > arena.size() - aligned) return 0;
        auto* bytes = arena.data() + aligned;
        std::memset(bytes, 0, size);
        const uint64_t address = reinterpret_cast<uint64_t>(bytes);
        offset = aligned + size;
        return address;
    }

    uint64_t cString(std::string_view text) {
        const std::string key(text);
        if (const auto found = strings.find(key); found != strings.end()) return found->second;
        const uint64_t address = allocateRaw(text.size() + 1, 1);
        if (address == 0) return 0;
        auto* bytes = reinterpret_cast<uint8_t*>(address);
        std::memcpy(bytes, text.data(), text.size());
        bytes[text.size()] = 0;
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

// Guest-side Objective-C and Swift objects live in translated memory rather
// than libobjc2's host object set. Their retain/release state is owned by the
// guest runtime, so the host ARC entry points must pass them through instead
// of rejecting a valid guest pointer.
bool isReadableGuestObject(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t object) {
    return object != 0 &&
        readableGuestBytes(frame, object, sizeof(uint64_t)) != nullptr;
}

// objc_retain_xN / objc_release_xN take their object in xN and move it to x0
// internally (objc4 retain-release-helpers-arm64.s). Parse the register index.
bool parseRegisterVariant(std::string_view symbol, std::string_view prefix,
                          unsigned& registerIndex) {
    if (!symbol.starts_with(prefix)) return false;
    const auto suffix = symbol.substr(prefix.size());
    if (suffix.empty()) return false;
    unsigned value = 0;
    for (const char ch : suffix) {
        if (ch < '0' || ch > '9') return false;
        value = value * 10U + static_cast<unsigned>(ch - '0');
        if (value > 31U) return false;
    }
    if (!((value >= 1U && value <= 15U) || (value >= 19U && value <= 28U)))
        return false;
    registerIndex = value;
    return true;
}

uint64_t variantObjectArgument(
    const exec::AArch64GuestServiceCallFrame& frame,
    unsigned registerIndex) {
    if (registerIndex <= 7U) return frame.generalPurpose[registerIndex];
    if (registerIndex == 8U) return frame.indirectResult;
    if (registerIndex >= 9U && registerIndex <= 15U)
        return frame.scratchGeneralPurpose[registerIndex - 9U];
    if (registerIndex >= 19U && registerIndex <= 28U)
        return frame.calleeSavedGeneralPurpose[registerIndex - 19U];
    return 0;
}

bool readGuestPropertySlot(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t object,
    intptr_t offset, bool atomic, uint64_t& result) {
    if (offset < 0) return false;
    const uint64_t address =
        object + static_cast<uint64_t>(offset);
    if (address < object || address > UINT64_MAX - sizeof(uint64_t)) {
        return false;
    }
    const auto* bytes =
        readableGuestBytes(frame, address, sizeof(uint64_t));
    if (bytes == nullptr) return false;
    if (atomic && (address & (alignof(uint64_t) - 1U)) == 0) {
        result = std::atomic_ref<uint64_t>(
            *reinterpret_cast<uint64_t*>(const_cast<uint8_t*>(bytes)))
            .load(std::memory_order_acquire);
    } else {
        std::memcpy(&result, bytes, sizeof(result));
    }
    return true;
}

bool writeGuestPropertySlot(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t object,
    intptr_t offset, uint64_t value) {
    if (offset < 0) return false;
    const uint64_t address =
        object + static_cast<uint64_t>(offset);
    if (address < object || address > UINT64_MAX - sizeof(uint64_t)) {
        return false;
    }
    auto* bytes = writableGuestBytes(frame, address, sizeof(uint64_t));
    if (bytes == nullptr) return false;
    if ((address & (alignof(uint64_t) - 1U)) == 0) {
        std::atomic_ref<uint64_t>(
            *reinterpret_cast<uint64_t*>(bytes))
            .store(value, std::memory_order_release);
    } else {
        std::memcpy(bytes, &value, sizeof(value));
    }
    return true;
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
        // Guest-class instances now live in translated guest memory. Resolve
        // their -init override through the guest class metadata so tail-calling
        // objc_alloc_init/objc_opt_new still invokes the guest initializer.
        if (const auto* bytes = readableGuestBytes(
                frame, frame.generalPurpose[0], sizeof(uint64_t));
            bytes != nullptr) {
            uint64_t cls = 0;
            std::memcpy(&cls, bytes, sizeof(cls));
            if (cls != 0) {
                if (const auto method = objc::resolveMethod(
                        cls, frame.generalPurpose[1], false);
                    method.has_value() && method->implementation != 0 &&
                    method->blockImplementation == 0) {
                    frame.scratch16 = method->implementation;
                    return core::Status::ok();
                }
            }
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
    bool& handled,
    const std::shared_ptr<Win32LibSystemProviderState>& systemState) {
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
            if (!status) {
                char extra[128]{};
                std::snprintf(
                    extra, sizeof(extra), " [lr=0x%llx cls=0x%llx sel=0x%llx imp=0x%llx]",
                    static_cast<unsigned long long>(frame.linkRegister),
                    static_cast<unsigned long long>(frame.generalPurpose[0]),
                    static_cast<unsigned long long>(frame.generalPurpose[1]),
                    static_cast<unsigned long long>(frame.generalPurpose[2]));
                return core::Status::error(status.code,
                                           status.message + extra);
            }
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
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            uint64_t result = 0;
            if (!objc::windowsObjectOptClassToken(object, result)) {
                const auto* bytes = readableGuestBytes(frame, object, sizeof(uint64_t));
                if (object != 0 && bytes == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "objc_opt_class receiver is outside readable guest memory");
                }
                if (bytes != nullptr) std::memcpy(&result, bytes, sizeof(result));
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_alloc_init" || symbol == "objc_opt_new") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [&appKit](auto& frame) {
            const uint64_t classToken = frame.generalPurpose[0];
            if (classToken == 0) {
                // Apple's objc_alloc_init/objc_opt_new return nil for a nil
                // class argument instead of trapping.
                // This binding is a tail-call trampoline (svc + br x16), so
                // every return path must point x16 at the guest return address.
                frame.generalPurpose[0] = 0;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            const uint64_t object = allocateProviderObject(appKit, classToken);
            if (object == 0) {
                std::string className;
                (void)objc::windowsRuntimeClassName(classToken, className);
                std::string imagePath;
                const bool haveImagePath =
                    objc::windowsClassImagePath(classToken, imagePath);
                char extra[256]{};
                std::snprintf(
                    extra, sizeof(extra),
                    " [cls=0x%llx lr=0x%llx image=%s]",
                    static_cast<unsigned long long>(classToken),
                    static_cast<unsigned long long>(frame.linkRegister),
                    haveImagePath ? imagePath.c_str() : "?");
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "objc_alloc_init class is not allocatable on Win32: " +
                    (className.empty() ? std::string("<unknown>") : className) +
                    extra);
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
    if (symbol == "objc_retainBlock") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [systemState](auto& frame) {
                const uint64_t block = frame.generalPurpose[0];
                if (block == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (systemState &&
                    readableGuestBytes(frame, block, 32) != nullptr) {
                    uint64_t result = 0;
                    const auto status =
                        win32LibSystemCopyGuestBlock(systemState, frame, block, result);
                    if (!status) return status;
                    frame.generalPurpose[0] = result;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
                    objc::copyWindowsBlock(reinterpret_cast<const void*>(block)));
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
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [systemState](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            const uint64_t result =
                objc::retainAutoreleaseReturnWindowsObject(object);
            frame.generalPurpose[0] =
                (result == 0 &&
                 (isReadableGuestObject(frame, object) ||
                  win32LibSystemIsDispatchObject(systemState, object)))
                    ? object
                    : result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_storeStrong") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t location = frame.generalPurpose[0];
            uint64_t oldValue = 0;
            if (location != 0) {
                auto* slot = writableGuestBytes(frame, location, sizeof(uint64_t));
                if (slot == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "objc_storeStrong location is unmapped");
                }
                std::memcpy(&oldValue, slot, sizeof(oldValue));
            }
            uint64_t newValue = frame.generalPurpose[1];
            uint64_t retained = 0;
            if (newValue != 0 &&
                objc::retainWindowsHostObject(newValue, retained)) {
                newValue = retained;
            }
            if (location != 0) {
                auto* slot = writableGuestBytes(frame, location, sizeof(uint64_t));
                if (slot == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "objc_storeStrong location is unmapped");
                }
                std::memcpy(slot, &newValue, sizeof(newValue));
            }
            if (oldValue != 0 && oldValue != newValue) {
                (void)objc::releaseWindowsHostObject(oldValue);
            }
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_storeWeak" || symbol == "objc_initWeak" ||
        symbol == "objc_storeWeakOrNil" || symbol == "objc_initWeakOrNil") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [symbol](auto& frame) {
            const uint64_t location = frame.generalPurpose[0];
            const uint64_t object = frame.generalPurpose[1];
            if (location != 0) {
                auto* slot = writableGuestBytes(frame, location,
                                                sizeof(uint64_t));
                if (slot == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "objc_storeWeak location is unmapped");
                }
                std::memcpy(slot, &object, sizeof(object));
            }
            const bool initializes = symbol == "objc_initWeak" ||
                                     symbol == "objc_initWeakOrNil";
            frame.generalPurpose[0] = location == 0 ? 0
                : (initializes ? location : object);
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_loadWeakRetained" || symbol == "objc_loadWeak") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [symbol](auto& frame) {
            const uint64_t location = frame.generalPurpose[0];
            uint64_t result = 0;
            if (location != 0) {
                const auto* slot = readableGuestBytes(
                    frame, location, sizeof(uint64_t));
                if (slot == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "objc_loadWeakRetained location is unmapped");
                }
                std::memcpy(&result, slot, sizeof(result));
            }
            if (result != 0) {
                uint64_t retained = 0;
                if (symbol == "objc_loadWeak") {
                    if (objc::retainAutoreleaseWindowsHostObject(
                            result, retained)) {
                        result = retained;
                    }
                } else if (objc::retainWindowsHostObject(result, retained)) {
                    result = retained;
                }
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_destroyWeak") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t location = frame.generalPurpose[0];
            if (location != 0) {
                auto* slot = writableGuestBytes(frame, location,
                                                sizeof(uint64_t));
                if (slot == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "objc_destroyWeak location is unmapped");
                }
                const uint64_t zero = 0;
                std::memcpy(slot, &zero, sizeof(zero));
            }
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_copyWeak" || symbol == "objc_moveWeak") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [symbol](auto& frame) {
            const uint64_t destination = frame.generalPurpose[0];
            const uint64_t source = frame.generalPurpose[1];
            if (destination != 0 && source != 0) {
                const auto* sourceSlot = readableGuestBytes(
                    frame, source, sizeof(uint64_t));
                auto* destinationSlot = writableGuestBytes(
                    frame, destination, sizeof(uint64_t));
                if (sourceSlot == nullptr || destinationSlot == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "objc weak reference copy location is unmapped");
                }
                uint64_t value = 0;
                std::memcpy(&value, sourceSlot, sizeof(value));
                std::memcpy(destinationSlot, &value, sizeof(value));
                if (symbol == "objc_moveWeak") {
                    const uint64_t zero = 0;
                    auto* sourceWritable = writableGuestBytes(
                        frame, source, sizeof(uint64_t));
                    if (sourceWritable != nullptr) {
                        std::memcpy(sourceWritable, &zero, sizeof(zero));
                    }
                }
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_setProperty_nonatomic_copy") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            const uint64_t value = frame.generalPurpose[2];
            const auto offset =
                static_cast<intptr_t>(static_cast<int64_t>(frame.generalPurpose[3]));
            if (!objc::setWindowsHostPropertyNonatomicCopy(
                    object, frame.generalPurpose[1], value, offset)) {
                if (object != 0 &&
                    !writeGuestPropertySlot(frame, object, offset, value)) {
                    return unsupportedObject("objc_setProperty_nonatomic_copy");
                }
            }
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_exception_throw" || symbol == "objc_exception_rethrow") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            (void)frame;
            return core::Status::error(
                core::StatusCode::Unsupported,
                "Objective-C exception unwinding is not available on Win32 "
                "(objc_exception_throw called)");
        }, guestAddress);
    }
    if (symbol == "objc_terminate") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            (void)frame;
            return core::Status::error(
                core::StatusCode::Unsupported,
                "Objective-C uncaught exception termination on Win32");
        }, guestAddress);
    }
    if (symbol == "objc_begin_catch") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            // The exception object is already in x0; return it unchanged.
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_end_catch") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_setExceptionPreprocessor") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            std::lock_guard lock(providerState().mutex);
            uint64_t previous = providerState().exceptionPreprocessor;
            if (previous == 0) {
                // Darwin installs a system exception preprocessor before
                // DVTFoundation's failure-hint preprocessor chains onto it.
                // Return an identity guest stub so chaining observes a callable
                // previous preprocessor instead of NULL.
                previous = objc::windowsGuestReturnSelfStubAddress();
            }
            providerState().exceptionPreprocessor = frame.generalPurpose[0];
            frame.generalPurpose[0] = previous;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_copyStruct") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t destination = frame.generalPurpose[0];
            const uint64_t source = frame.generalPurpose[1];
            const size_t size = static_cast<size_t>(frame.generalPurpose[2]);
            if (size == 0) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
            const auto* input = readableGuestBytes(frame, source, size);
            auto* output = writableGuestBytes(frame, destination, size);
            if (input == nullptr || output == nullptr) {
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "objc_copyStruct memory range is unmapped");
            }
            std::memmove(output, input, size);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_setProperty_atomic" ||
        symbol == "objc_setProperty_nonatomic") {
        const bool atomic = symbol == "objc_setProperty_atomic";
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [atomic, symbol](auto& frame) {
                const uint64_t object = frame.generalPurpose[0];
                const uint64_t value = frame.generalPurpose[2];
                const auto offset = static_cast<intptr_t>(
                    static_cast<int64_t>(frame.generalPurpose[3]));
                const bool stored = atomic
                    ? objc::setWindowsHostPropertyAtomicCopy(
                          object, frame.generalPurpose[1], value, offset)
                    : objc::setWindowsHostPropertyNonatomicCopy(
                          object, frame.generalPurpose[1], value, offset);
                if (!stored && object != 0 &&
                    !writeGuestPropertySlot(frame, object, offset, value)) {
                    return unsupportedObject(symbol);
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "objc_opt_respondsToSelector") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = objc::windowsObjectRespondsToSelector(
                    frame.generalPurpose[0], frame.generalPurpose[1]) ? 1U : 0U;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "method_getName") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    objc::windowsMethodGetName(frame.generalPurpose[0]);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "method_getTypeEncoding") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::lock_guard lock(providerState().mutex);
                const std::string text =
                    objc::windowsMethodGetTypeEncoding(frame.generalPurpose[0]);
                frame.generalPurpose[0] = providerState().cString(text);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "method_getDescription") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                const uint64_t method = frame.generalPurpose[0];
                if (method == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                auto& state = providerState();
                std::lock_guard lock(state.mutex);
                if (const auto existing = state.methodDescriptions.find(method);
                    existing != state.methodDescriptions.end()) {
                    frame.generalPurpose[0] = existing->second;
                    return core::Status::ok();
                }
                const uint64_t description = state.allocateRaw(16, 8);
                if (description == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::error(core::StatusCode::ResourceExhausted,
                                               "libobjc method description arena exhausted");
                }
                const uint64_t selector = objc::windowsMethodGetName(method);
                const uint64_t types = state.cString(
                    objc::windowsMethodGetTypeEncoding(method));
                auto* fields = reinterpret_cast<uint64_t*>(description);
                fields[0] = selector;
                fields[1] = types;
                state.methodDescriptions.emplace(method, description);
                frame.generalPurpose[0] = description;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "method_copyReturnType") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::lock_guard lock(providerState().mutex);
                const std::string text =
                    objcMethodReturnTypeEncoding(frame.generalPurpose[0]);
                frame.generalPurpose[0] =
                    text.empty() ? 0 : providerState().cString(text);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "method_getReturnType") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                const std::string text =
                    objcMethodReturnTypeEncoding(frame.generalPurpose[0]);
                const uint64_t destination = frame.generalPurpose[1];
                const size_t capacity =
                    static_cast<size_t>(frame.generalPurpose[2]);
                if (destination != 0 && capacity != 0) {
                    const size_t copied = (std::min)(text.size(), capacity - 1U);
                    auto* out = writableGuestBytes(frame, destination, copied + 1U);
                    if (out == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "method_getReturnType destination is unmapped");
                    }
                    if (copied != 0) std::memcpy(out, text.data(), copied);
                    out[copied] = 0;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "method_getArgumentType") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                const std::string text = objc::windowsMethodCopyArgumentType(
                    frame.generalPurpose[0],
                    static_cast<uint32_t>(frame.generalPurpose[1]));
                const uint64_t destination = frame.generalPurpose[2];
                const size_t capacity =
                    static_cast<size_t>(frame.generalPurpose[3]);
                if (destination != 0 && capacity != 0) {
                    const size_t copied = (std::min)(text.size(), capacity - 1U);
                    auto* out = writableGuestBytes(frame, destination, copied + 1U);
                    if (out == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "method_getArgumentType destination is unmapped");
                    }
                    if (copied != 0) std::memcpy(out, text.data(), copied);
                    out[copied] = 0;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "method_getNumberOfArguments") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = objc::windowsMethodGetNumberOfArguments(
                    frame.generalPurpose[0]);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "method_copyArgumentType") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::lock_guard lock(providerState().mutex);
                const std::string text = objc::windowsMethodCopyArgumentType(
                    frame.generalPurpose[0],
                    static_cast<uint32_t>(frame.generalPurpose[1]));
                frame.generalPurpose[0] = providerState().cString(text);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "method_setImplementation") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = objc::windowsMethodSetImplementation(
                    frame.generalPurpose[0], frame.generalPurpose[1]);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "class_replaceMethod") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::string types;
                auto status = readGuestCString(frame, frame.generalPurpose[3],
                                               types, "class_replaceMethod types");
                if (!status) return status;
                frame.generalPurpose[0] = objc::windowsClassReplaceMethod(
                    frame.generalPurpose[0], frame.generalPurpose[1],
                    frame.generalPurpose[2], types);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "class_copyMethodList" ||
        symbol == "class_copyIvarList" ||
        symbol == "class_copyPropertyList" ||
        symbol == "class_copyProtocolList") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [symbol](auto& frame) {
                std::vector<uint64_t> items;
                if (symbol == "class_copyMethodList")
                    items = objc::windowsClassCopyMethodList(frame.generalPurpose[0]);
                else if (symbol == "class_copyIvarList")
                    items = objc::windowsClassCopyIvarList(frame.generalPurpose[0]);
                else if (symbol == "class_copyPropertyList")
                    items = objc::windowsClassCopyPropertyList(frame.generalPurpose[0]);
                else
                    items = objc::windowsClassCopyProtocolList(frame.generalPurpose[0]);
                std::lock_guard lock(providerState().mutex);
                const uint64_t outCount = frame.generalPurpose[1];
                if (outCount != 0) {
                    const uint32_t count = static_cast<uint32_t>(items.size());
                    auto* bytes = writableGuestBytes(frame, outCount, sizeof(count));
                    if (bytes != nullptr) std::memcpy(bytes, &count, sizeof(count));
                }
                if (items.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const uint64_t array = providerState().allocateRaw(
                    items.size() * sizeof(uint64_t), 8);
                if (array == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::error(core::StatusCode::ResourceExhausted,
                                               "libobjc list arena exhausted");
                }
                std::memcpy(reinterpret_cast<void*>(array), items.data(),
                            items.size() * sizeof(uint64_t));
                frame.generalPurpose[0] = array;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "class_getInstanceVariable") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::string name;
                auto status = readGuestCString(frame, frame.generalPurpose[1],
                                               name, "class_getInstanceVariable name");
                if (!status) return status;
                frame.generalPurpose[0] =
                    objc::windowsClassGetInstanceVariable(frame.generalPurpose[0], name);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "ivar_getName" || symbol == "ivar_getTypeEncoding") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [symbol](auto& frame) {
                std::lock_guard lock(providerState().mutex);
                const std::string text = symbol == "ivar_getName"
                    ? objc::windowsIvarGetName(frame.generalPurpose[0])
                    : objc::windowsIvarGetTypeEncoding(frame.generalPurpose[0]);
                frame.generalPurpose[0] = providerState().cString(text);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "property_getName") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::lock_guard lock(providerState().mutex);
                const std::string text =
                    objc::windowsPropertyGetName(frame.generalPurpose[0]);
                frame.generalPurpose[0] = providerState().cString(text);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "property_copyAttributeValue") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::string attribute;
                auto status = readGuestCString(frame, frame.generalPurpose[1],
                                               attribute,
                                               "property_copyAttributeValue name");
                if (!status) return status;
                std::lock_guard lock(providerState().mutex);
                const std::string text = objc::windowsPropertyCopyAttributeValue(
                    frame.generalPurpose[0], attribute);
                frame.generalPurpose[0] = providerState().cString(text);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "protocol_getMethodDescription") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                uint64_t selector = 0;
                std::string types;
                objc::windowsProtocolGetMethodDescription(
                    frame.generalPurpose[0], frame.generalPurpose[1],
                    frame.generalPurpose[2] != 0, frame.generalPurpose[3] != 0,
                    selector, types);
                std::lock_guard lock(providerState().mutex);
                frame.generalPurpose[0] = selector;
                frame.generalPurpose[1] = types.empty()
                    ? 0 : providerState().cString(types);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "protocol_copyMethodDescriptionList") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                const auto list = objc::windowsProtocolCopyMethodDescriptionList(
                    frame.generalPurpose[0], frame.generalPurpose[1] != 0,
                    frame.generalPurpose[2] != 0);
                std::lock_guard lock(providerState().mutex);
                if (frame.generalPurpose[3] != 0) {
                    const uint32_t count = static_cast<uint32_t>(list.size());
                    auto* out = writableGuestBytes(frame, frame.generalPurpose[3],
                                                   sizeof(count));
                    if (out != nullptr) std::memcpy(out, &count, sizeof(count));
                }
                if (list.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const uint64_t array = providerState().allocateRaw(
                    list.size() * 16, 8);
                if (array == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::error(core::StatusCode::ResourceExhausted,
                                               "libobjc protocol list arena exhausted");
                }
                auto* entries = reinterpret_cast<uint64_t*>(array);
                for (size_t index = 0; index < list.size(); ++index) {
                    entries[index * 2] = list[index].selector;
                    entries[index * 2 + 1] = providerState().cString(list[index].types);
                }
                frame.generalPurpose[0] = array;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "_protocol_getMethodTypeEncoding") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                const std::string types = objc::windowsProtocolGetMethodTypeEncoding(
                    frame.generalPurpose[0], frame.generalPurpose[1],
                    frame.generalPurpose[2] != 0, frame.generalPurpose[3] != 0);
                std::lock_guard lock(providerState().mutex);
                frame.generalPurpose[0] = types.empty()
                    ? 0 : providerState().cString(types);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "objc_allocateProtocol") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::string name;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               name, "objc_allocateProtocol name");
                if (!status) return status;
                frame.generalPurpose[0] = objc::windowsObjcAllocateProtocol(name);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "objc_registerProtocol") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                objc::windowsObjcRegisterProtocol(frame.generalPurpose[0]);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "objc_copyClassList") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                const auto classes = objc::windowsObjcCopyClassList();
                if (frame.generalPurpose[0] != 0) {
                    const uint32_t count = static_cast<uint32_t>(classes.size());
                    auto* out = writableGuestBytes(frame, frame.generalPurpose[0],
                                                   sizeof(count));
                    if (out != nullptr) std::memcpy(out, &count, sizeof(count));
                }
                if (classes.empty()) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                std::lock_guard lock(providerState().mutex);
                const uint64_t array = providerState().allocateRaw(
                    classes.size() * sizeof(uint64_t), 8);
                if (array == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::error(core::StatusCode::ResourceExhausted,
                                               "libobjc class list arena exhausted");
                }
                std::memcpy(reinterpret_cast<void*>(array), classes.data(),
                            classes.size() * sizeof(uint64_t));
                frame.generalPurpose[0] = array;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "objc_copyClassNamesForImage" ||
        symbol == "objc_copyClassNamesForImageHeader") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                if (frame.generalPurpose[1] != 0) {
                    uint32_t zero = 0;
                    auto* out = writableGuestBytes(frame, frame.generalPurpose[1],
                                                   sizeof(zero));
                    if (out != nullptr) std::memcpy(out, &zero, sizeof(zero));
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "class_getImageName") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "objc_getMetaClass") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::string name;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               name, "objc_getMetaClass name");
                if (!status) return status;
                frame.generalPurpose[0] = objc::windowsObjcGetMetaClass(name);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "sel_getUid" || symbol == "sel_lookUpByName") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                std::string name;
                auto status = readGuestCString(frame, frame.generalPurpose[0],
                                               name, "sel_getUid name");
                if (!status) return status;
                frame.generalPurpose[0] = objc::windowsSelGetUid(name);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "object_isClass") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    objc::windowsObjectIsClass(frame.generalPurpose[0]) ? 1U : 0U;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "object_getIndexedIvars") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    objc::windowsObjectGetIndexedIvars(frame.generalPurpose[0]);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "object_getIvar") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                const uint64_t object = frame.generalPurpose[0];
                const uint64_t ivar = frame.generalPurpose[1];
                uint64_t offset = 0;
                if (objc::windowsGuestIvarOffset(ivar, offset)) {
                    uint64_t value = 0;
                    if (const auto* bytes = readableGuestBytes(
                            frame, object + offset, sizeof(value));
                        bytes != nullptr) {
                        std::memcpy(&value, bytes, sizeof(value));
                    }
                    frame.generalPurpose[0] = value;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = objc::windowsObjectGetIvar(object, ivar);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "object_setIvar") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                const uint64_t object = frame.generalPurpose[0];
                const uint64_t ivar = frame.generalPurpose[1];
                uint64_t offset = 0;
                if (objc::windowsGuestIvarOffset(ivar, offset)) {
                    auto* bytes = writableGuestBytes(
                        frame, object + offset, sizeof(uint64_t));
                    if (bytes == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "object_setIvar target is outside writable memory");
                    }
                    const uint64_t value = frame.generalPurpose[2];
                    std::memcpy(bytes, &value, sizeof(value));
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                objc::windowsObjectSetIvar(
                    object, ivar, frame.generalPurpose[2]);
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "imp_implementationWithBlock") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [systemState](auto& frame) {
                const uint64_t block = frame.generalPurpose[0];
                if (block == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                uint64_t retained = block;
                if (systemState &&
                    readableGuestBytes(frame, block, 32) != nullptr) {
                    const auto status = win32LibSystemCopyGuestBlock(
                        systemState, frame, block, retained);
                    if (!status) return status;
                } else {
                    retained = reinterpret_cast<uint64_t>(
                        objc::copyWindowsBlock(
                            reinterpret_cast<const void*>(block)));
                }
                frame.generalPurpose[0] =
                    objc::windowsImpImplementationWithBlock(retained);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "_class_isSwift") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "_class_setCustomDeallocInitiation") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "OBJC_EHTYPE_id" || symbol == "objc_ehtype_vtable" ||
        symbol == "objc_debug_tag60_permutations" ||
        symbol == "objc_debug_taggedpointer_mask" ||
        symbol == "objc_debug_taggedpointer_obfuscator" ||
        symbol == "objc_class_abi_version") {
        std::lock_guard lock(providerState().mutex);
        const size_t size = symbol == "OBJC_EHTYPE_id" ? 64 :
            symbol == "objc_ehtype_vtable" ? 64 :
            symbol == "objc_debug_tag60_permutations" ? 16 : 8;
        const uint64_t address = providerState().allocateRaw(size, 16);
        if (address == 0) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "libobjc data arena exhausted");
        }
        if (symbol == "objc_debug_taggedpointer_mask") {
            const uint64_t mask = 7;
            std::memcpy(reinterpret_cast<void*>(address), &mask, sizeof(mask));
        } else if (symbol == "objc_class_abi_version") {
            const uint64_t version = 1;
            std::memcpy(reinterpret_cast<void*>(address), &version, sizeof(version));
        }
        guestAddress = address;
        return core::Status::ok();
    }
    if (symbol == "_objc_personality_v0" || symbol == "__objc_personality_v0") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            // _URC_CONTINUE_UNWIND: no ObjC handler installed on this frame.
            frame.generalPurpose[0] = 8;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_autoreleasePoolPush" ||
        symbol == "_objc_autoreleasePoolPush") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            frame.generalPurpose[0] = objc::pushWindowsAutoreleasePool();
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_autoreleasePoolPop" ||
        symbol == "_objc_autoreleasePoolPop") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            objc::popWindowsAutoreleasePool(frame.generalPurpose[0]);
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_autorelease") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [systemState](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            uint64_t result = 0;
            if (!objc::autoreleaseWindowsHostObject(object, result)) {
                if (!isReadableGuestObject(frame, object) &&
                    !win32LibSystemIsDispatchObject(systemState, object)) {
                    return unsupportedObject("objc_autorelease");
                }
                result = object;
            }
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
    if (symbol == "class_getVersion" || symbol == "class_setVersion") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [symbol](auto& frame) {
                auto& state = providerState();
                std::lock_guard lock(state.mutex);
                if (symbol == "class_setVersion") {
                    state.classVersions[frame.generalPurpose[0]] =
                        static_cast<int32_t>(frame.generalPurpose[1]);
                    frame.generalPurpose[0] = 0;
                } else {
                    const auto found =
                        state.classVersions.find(frame.generalPurpose[0]);
                    frame.generalPurpose[0] =
                        static_cast<uint64_t>(static_cast<int64_t>(
                            found == state.classVersions.end()
                                ? 0 : found->second));
                }
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "class_getProperty") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                uint64_t cls = frame.generalPurpose[0];
                std::string name;
                auto status = readGuestCString(frame, frame.generalPurpose[1],
                                               name, "class_getProperty name");
                if (!status) return status;
                for (size_t depth = 0; cls != 0 && depth < 64; ++depth) {
                    for (const uint64_t property :
                         objc::windowsClassCopyPropertyList(cls)) {
                        if (objc::windowsPropertyGetName(property) == name) {
                            frame.generalPurpose[0] = property;
                            return core::Status::ok();
                        }
                    }
                    uint64_t superclass = 0;
                    if (!objc::windowsHostClassSuperclass(cls, superclass)) {
                        const auto guest = objc::superclassAddress(cls);
                        superclass = guest.value_or(0);
                    }
                    if (superclass == cls) break;
                    cls = superclass;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "object_getMethodImplementation") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [](auto& frame) {
                const uint64_t object = frame.generalPurpose[0];
                const uint64_t selector = frame.generalPurpose[1];
                if (object == 0 || selector == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (const auto host =
                        objc::resolveWindowsHostMethod(object, selector);
                    host.has_value()) {
                    frame.generalPurpose[0] = host->implementation;
                    return core::Status::ok();
                }
                uint64_t cls = 0;
                if (!objc::windowsObjectClassToken(object, cls)) {
                    if (const auto* bytes = readableGuestBytes(
                            frame, object, sizeof(uint64_t));
                        bytes != nullptr) {
                        std::memcpy(&cls, bytes, sizeof(cls));
                    }
                }
                if (cls != 0) {
                    if (const auto method =
                            objc::resolveMethod(cls, selector, false);
                        method.has_value()) {
                        frame.generalPurpose[0] = method->implementation;
                        return core::Status::ok();
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "objc_copyImageNames") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [systemState](auto& frame) {
                const auto paths = win32LibSystemImagePaths(systemState);
                auto& state = providerState();
                std::lock_guard lock(state.mutex);
                if (frame.generalPurpose[0] != 0) {
                    const uint32_t count = static_cast<uint32_t>(paths.size());
                    auto* out = writableGuestBytes(frame, frame.generalPurpose[0],
                                                   sizeof(count));
                    if (out != nullptr) std::memcpy(out, &count, sizeof(count));
                }
                if (paths.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const uint64_t array = state.allocateRaw(
                    paths.size() * sizeof(uint64_t), 8);
                if (array == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "libobjc image name arena exhausted");
                }
                auto* entries = reinterpret_cast<uint64_t*>(array);
                for (size_t index = 0; index < paths.size(); ++index) {
                    entries[index] = state.cString(paths[index]);
                }
                frame.generalPurpose[0] = array;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "object_getClass") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            uint64_t result = 0;
            if (objc::windowsObjectClassToken(frame.generalPurpose[0], result)) {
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
            const uint64_t object = frame.generalPurpose[0];
            const auto offset = static_cast<intptr_t>(
                static_cast<int64_t>(frame.generalPurpose[2]));
            if (!objc::getWindowsHostProperty(
                    object, frame.generalPurpose[1], offset,
                    frame.generalPurpose[3] != 0, result)) {
                if (object != 0 &&
                    !readGuestPropertySlot(frame, object, offset,
                                           frame.generalPurpose[3] != 0,
                                           result)) {
                    return unsupportedObject("objc_getProperty");
                }
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_setProperty_atomic_copy") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            const uint64_t value = frame.generalPurpose[2];
            const auto offset = static_cast<intptr_t>(
                static_cast<int64_t>(frame.generalPurpose[3]));
            if (!objc::setWindowsHostPropertyAtomicCopy(
                    object, frame.generalPurpose[1], value, offset)) {
                if (object != 0 &&
                    !writeGuestPropertySlot(frame, object, offset, value)) {
                    return unsupportedObject("objc_setProperty_atomic_copy");
                }
            }
            return core::Status::ok();
        }, guestAddress);
    }

    if (symbol == "objc_retain" ||
        symbol == "objc_retainAutoreleasedReturnValue") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [symbol, systemState](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            uint64_t result = 0;
            if (!objc::retainWindowsHostObject(object, result)) {
                if (win32LibSystemIsDispatchObject(systemState, object)) {
                    frame.generalPurpose[0] = object;
                    return core::Status::ok();
                }
                if (!isReadableGuestObject(frame, object)) {
                    char detail[400]{};
                    uint64_t probes[2]{};
                    SIZE_T readBytes = 0;
                    const BOOL readable = ReadProcessMemory(
                        GetCurrentProcess(), reinterpret_cast<const void*>(object),
                        probes, sizeof(probes), &readBytes);
                    std::string isaName;
                    if (readable) {
                        (void)objc::windowsRuntimeClassName(probes[0], isaName);
                    }
                    std::snprintf(detail, sizeof(detail),
                                  " [objc object=%#llx lr=%#llx sp=%#llx x19=%#llx x20=%#llx mem=%d/%llu:%#llx,%#llx isaClass=%s]",
                                  static_cast<unsigned long long>(object),
                                  static_cast<unsigned long long>(frame.linkRegister),
                                  static_cast<unsigned long long>(frame.stackPointer),
                                  static_cast<unsigned long long>(
                                      frame.calleeSavedGeneralPurpose[0]),
                                  static_cast<unsigned long long>(
                                      frame.calleeSavedGeneralPurpose[1]),
                                  static_cast<int>(readable),
                                  static_cast<unsigned long long>(readBytes),
                                  static_cast<unsigned long long>(probes[0]),
                                  static_cast<unsigned long long>(probes[1]),
                                  isaName.c_str());
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        std::string("libobjc provider received an object outside the Win32 host runtime: ") +
                            std::string(symbol) + detail);
                }
                result = object;
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_claimAutoreleasedReturnValue") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [systemState](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            uint64_t result = 0;
            if (!objc::autoreleaseReturnWindowsHostObject(object, result)) {
                if (win32LibSystemIsDispatchObject(systemState, object)) {
                    frame.generalPurpose[0] = object;
                    return core::Status::ok();
                }
                if (!isReadableGuestObject(frame, object)) {
                    char detail[512]{};
                    uint64_t lowerBase = 0;
                    uint64_t lowerSize = 0;
                    uint64_t upperBase = ~uint64_t{0};
                    uint64_t upperSize = 0;
                    uint64_t bigBase = 0;
                    uint64_t bigSize = 0;
                    for (const auto& region : frame.memory) {
                        if (region.guestBase <= object &&
                            region.guestBase >= lowerBase) {
                            lowerBase = region.guestBase;
                            lowerSize = region.size;
                        }
                        if (region.guestBase > object &&
                            region.guestBase < upperBase) {
                            upperBase = region.guestBase;
                            upperSize = region.size;
                        }
                        if (region.size > bigSize) {
                            bigBase = region.guestBase;
                            bigSize = region.size;
                        }
                    }
                    uint64_t probes[4]{};
                    SIZE_T readBytes = 0;
                    const BOOL readable = ReadProcessMemory(
                        GetCurrentProcess(), reinterpret_cast<const void*>(object),
                        probes, sizeof(probes), &readBytes);
                    std::string objectClassName;
                    if (readable) {
                        (void)objc::windowsRuntimeClassName(probes[0], objectClassName);
                    }
                    std::snprintf(
                        detail, sizeof(detail),
                        " [object=%#llx regions=%zu lower=%#llx+%#llx upper=%#llx+%#llx "
                        "big=%#llx+%#llx mem=%d/%llu:%#llx,%#llx,%#llx,%#llx isaClass=%s]",
                        static_cast<unsigned long long>(object),
                        frame.memory.size(),
                        static_cast<unsigned long long>(lowerBase),
                        static_cast<unsigned long long>(lowerSize),
                        static_cast<unsigned long long>(upperBase),
                        static_cast<unsigned long long>(upperSize),
                        static_cast<unsigned long long>(bigBase),
                        static_cast<unsigned long long>(bigSize),
                        static_cast<int>(readable),
                        static_cast<unsigned long long>(readBytes),
                        static_cast<unsigned long long>(probes[0]),
                        static_cast<unsigned long long>(probes[1]),
                        static_cast<unsigned long long>(probes[2]),
                        static_cast<unsigned long long>(probes[3]),
                        objectClassName.c_str());
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        std::string("libobjc provider received an object outside the Win32 host runtime: "
                                    "objc_claimAutoreleasedReturnValue") + detail);
                }
                result = object;
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_retainAutorelease") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [systemState](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            uint64_t result = 0;
            if (!objc::retainAutoreleaseWindowsHostObject(object, result)) {
                if (!isReadableGuestObject(frame, object) &&
                    !win32LibSystemIsDispatchObject(systemState, object)) {
                    return unsupportedObject("objc_retainAutorelease");
                }
                result = object;
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_autoreleaseReturnValue") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [systemState](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            uint64_t result = 0;
            if (!objc::autoreleaseReturnWindowsHostObject(object, result)) {
                if (!isReadableGuestObject(frame, object) &&
                    !win32LibSystemIsDispatchObject(systemState, object)) {
                    return unsupportedObject("objc_autoreleaseReturnValue");
                }
                result = object;
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "objc_release") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [systemState](auto& frame) {
            const uint64_t object = frame.generalPurpose[0];
            if (!objc::releaseWindowsHostObject(object) &&
                !isReadableGuestObject(frame, object) &&
                !win32LibSystemIsDispatchObject(systemState, object)) {
                return unsupportedObject("objc_release");
            }
            return core::Status::ok();
        }, guestAddress);
    }
    {
        unsigned variantRegister = 0;
        if (parseRegisterVariant(symbol, "objc_retain_x", variantRegister)) {
            return bindWin32ProviderCall("libobjc", symbolName, bridge,
                [symbol, variantRegister, systemState](auto& frame) {
                    const uint64_t object =
                        variantObjectArgument(frame, variantRegister);
                    uint64_t result = 0;
                    if (!objc::retainWindowsHostObject(object, result)) {
                        if (!isReadableGuestObject(frame, object) &&
                            !win32LibSystemIsDispatchObject(systemState, object)) {
                            return unsupportedObject(symbol);
                        }
                        result = object;
                    }
                    frame.generalPurpose[0] = result;
                    return core::Status::ok();
                }, guestAddress);
        }
        if (parseRegisterVariant(symbol, "objc_release_x", variantRegister)) {
            return bindWin32ProviderCall("libobjc", symbolName, bridge,
                [symbol, variantRegister, systemState](auto& frame) {
                    const uint64_t object =
                        variantObjectArgument(frame, variantRegister);
                    if (!objc::releaseWindowsHostObject(object) &&
                        !isReadableGuestObject(frame, object) &&
                        !win32LibSystemIsDispatchObject(systemState, object)) {
                        return unsupportedObject(symbol);
                    }
                    return core::Status::ok();
                }, guestAddress);
        }
    }
    if (symbol == "_objc_beginClassEnumeration") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t image = frame.generalPurpose[0];
            const uint64_t namePrefix = frame.generalPurpose[1];
            const uint64_t conformingTo = frame.generalPurpose[2];
            const uint64_t subclassing = frame.generalPurpose[3];
            const uint64_t enumerator = frame.generalPurpose[4];
            std::string prefix;
            if (namePrefix != 0) {
                auto status = readGuestCString(frame, namePrefix, prefix,
                                               "Objective-C enumeration prefix");
                if (!status) return status;
            }
            auto* bytes = enumerator == 0 ? nullptr
                : writableGuestBytes(frame, enumerator, 64);
            if (bytes == nullptr) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "objc_class_enumerator_t is unmapped");
            }
            std::memset(bytes, 0, 64);
            const uint64_t namePrefixLength = prefix.size();
            std::memcpy(bytes + 0, &image, sizeof(image));
            std::memcpy(bytes + 8, &namePrefix, sizeof(namePrefix));
            std::memcpy(bytes + 16, &conformingTo, sizeof(conformingTo));
            std::memcpy(bytes + 24, &subclassing, sizeof(subclassing));
            std::memcpy(bytes + 32, &namePrefixLength, sizeof(namePrefixLength));
            auto& state = providerState();
            std::lock_guard lock(state.mutex);
            auto& enumeration = state.enumerations[enumerator];
            enumeration = ClassEnumeration{};
            enumeration.classes = objc::windowsRuntimeClasses();
            enumeration.prefix = std::move(prefix);
            enumeration.conformingTo = conformingTo;
            enumeration.subclassing = subclassing;
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "_objc_enumerateNextClass") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            const uint64_t enumerator = frame.generalPurpose[0];
            ClassEnumeration snapshot;
            bool found = false;
            {
                auto& state = providerState();
                std::lock_guard lock(state.mutex);
                const auto it = state.enumerations.find(enumerator);
                if (it != state.enumerations.end()) {
                    snapshot = it->second;
                    found = true;
                }
            }
            uint64_t result = 0;
            if (found) {
                while (snapshot.next < snapshot.classes.size()) {
                    const uint64_t cls = snapshot.classes[snapshot.next++];
                    std::string name;
                    if (!objc::windowsRuntimeClassName(cls, name)) continue;
                    if (!snapshot.prefix.empty() &&
                        name.compare(0, snapshot.prefix.size(), snapshot.prefix) != 0)
                        continue;
                    if (snapshot.conformingTo != 0 &&
                        !objc::windowsRuntimeClassConformsToProtocol(
                            cls, snapshot.conformingTo))
                        continue;
                    if (snapshot.subclassing != 0) {
                        bool matches = false;
                        uint64_t current = cls;
                        for (size_t depth = 0; depth < 256 && current != 0; ++depth) {
                            if (current == snapshot.subclassing) { matches = true; break; }
                            const auto superclass = objc::windowsSuperclassToken(current);
                            if (!superclass.has_value() || *superclass == 0) break;
                            current = *superclass;
                        }
                        if (!matches) continue;
                    }
                    result = cls;
                    break;
                }
                auto& state = providerState();
                std::lock_guard lock(state.mutex);
                const auto it = state.enumerations.find(enumerator);
                if (it != state.enumerations.end()) {
                    it->second.next = snapshot.next;
                    if (result == 0) state.enumerations.erase(it);
                }
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        }, guestAddress);
    }
    if (symbol == "_objc_endClassEnumeration") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge, [](auto& frame) {
            auto& state = providerState();
            std::lock_guard lock(state.mutex);
            state.enumerations.erase(frame.generalPurpose[0]);
            frame.generalPurpose[0] = 0;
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
    if (symbol == "objc_addLoadImageFunc") {
        return bindWin32ProviderCall("libobjc", symbolName, bridge,
            [systemState](auto& frame) {
                const uint64_t callback = frame.generalPurpose[0];
                if (std::getenv("MOSAIC_TRACE_LOADIMAGE")) {
                    std::fprintf(stderr,
                        "[MosaicLoadImage] add callback=%llx state=%d\n",
                        static_cast<unsigned long long>(callback),
                        systemState ? 1 : 0);
                }
                if (callback != 0) {
                    objc::addWindowsLoadImageFunction(callback);
                    if (systemState) {
                        auto status = notifyWin32LibSystemExistingImages(
                            systemState, callback);
                        if (!status) return status;
                    }
                }
                frame.generalPurpose[0] = 0;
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
