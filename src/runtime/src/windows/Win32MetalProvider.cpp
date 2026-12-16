// Mosaic — Win32 Metal/MW capability provider for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32MetalProvider.h"

#if defined(_WIN32)
#include <array>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32FoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

constexpr std::array<std::string_view, 15> kMetalClasses{
    "MTLCaptureDescriptor", "MTLCaptureManager", "MTLCompileOptions",
    "MTLComputePipelineDescriptor", "MTLDepthStencilDescriptor",
    "MTLLogContainer", "MTLRasterizationRateSampleArray",
    "MTLRenderPassDescriptor", "MTLRenderPipelineDescriptor",
    "MTLSamplerDescriptor", "MTLSharedEventListener",
    "MTLStageInputOutputDescriptor", "MTLStencilDescriptor",
    "MTLTextureDescriptor", "MTLVertexDescriptor"};
core::Status ensureMetalClasses() {
    void* objectClass = nullptr;
    auto status = objc::ensureWindowsHostClass("NSObject", {}, objectClass);
    if (!status) return status;
    for (const auto className : kMetalClasses) {
        void* cls = nullptr;
        status = objc::ensureWindowsHostClass(className, "NSObject", cls);
        if (!status) return status;
    }
    return core::Status::ok();
}

std::string_view classFromSymbol(std::string_view symbol, bool& metaclass) {
    constexpr std::string_view classPrefix = "OBJC_CLASS_$_";
    constexpr std::string_view metaPrefix = "OBJC_METACLASS_$_";
    metaclass = false;
    if (symbol.starts_with(classPrefix)) return symbol.substr(classPrefix.size());
    if (symbol.starts_with(metaPrefix)) {
        metaclass = true;
        return symbol.substr(metaPrefix.size());
    }
    return {};
}

bool knownMetalClass(std::string_view className) {
    for (const auto candidate : kMetalClasses)
        if (candidate == className) return true;
    return false;
}

struct MetalDataState {
    std::mutex mutex;
    std::unordered_map<std::string, uint64_t> slots;
};

MetalDataState& metalDataState() {
    static MetalDataState value;
    return value;
}

bool metalDataSymbol(std::string_view symbol, uint64_t& address) {
    constexpr std::array<std::pair<std::string_view, std::string_view>, 3>
        kNotificationConstants{{
            {"MTLDeviceWasAddedNotification", "MTLDeviceWasAdded"},
            {"MTLDeviceWasRemovedNotification", "MTLDeviceWasRemoved"},
            {"MTLDeviceRemovalRequestedNotification",
             "MTLDeviceRemovalRequested"},
        }};
    for (const auto& constant : kNotificationConstants) {
        if (symbol != constant.first) continue;
        auto& value = metalDataState();
        std::lock_guard lock(value.mutex);
        const std::string key(symbol);
        if (const auto found = value.slots.find(key); found != value.slots.end()) {
            address = reinterpret_cast<uint64_t>(&found->second);
            return true;
        }
        const uint64_t string = win32FoundationStringConstant(constant.second);
        if (string == 0) return false;
        auto [inserted, first] = value.slots.emplace(key, string);
        address = reinterpret_cast<uint64_t>(&inserted->second);
        return true;
    }
    return false;
}

}  // namespace
bool isWin32MetalInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "Metal" || base == "MW";
}

core::Status resolveWin32MetalProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    guestAddress = 0;
    handled = true;
    const auto symbol = bareSymbol(symbolName);
    if (metalDataSymbol(symbol, guestAddress)) {
        return core::Status::ok();
    }
    auto status = ensureMetalClasses();
    if (!status) return status;

    bool metaclass = false;
    const auto className = classFromSymbol(symbol, metaclass);
    if (className.empty() || !knownMetalClass(className)) {
        handled = false;
        return core::Status::ok();
    }
    void* cls = metaclass ? objc::nativeMetaClass(className)
                          : objc::nativeClass(className);
    if (cls == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Metal compatibility class is unavailable");
    }
    guestAddress = reinterpret_cast<uint64_t>(cls);
    return core::Status::ok();
}
core::Status bindWin32MetalProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    auto status = resolveWin32MetalProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;

    const auto symbol = bareSymbol(symbolName);
    if (symbol == "MTLCreateSystemDefaultDevice") {
        handled = true;
        return bindWin32ProviderCall("MW", symbolName, bridge,
            [](auto& frame) -> core::Status {
                // Windows has no native Metal device. Returning nil is the correct
                // capability signal and lets Qt select another graphics backend.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "MTLCopyAllDevices") {
        handled = true;
        return bindWin32ProviderCall("MW", symbolName, bridge,
            [](auto& frame) -> core::Status {
                const uint64_t array = win32FoundationEmptyArray();
                if (array == 0) {
                    return core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "Metal device array allocation failed");
                }
                frame.generalPurpose[0] = array;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "MTLCopyAllDevicesWithObserver") {
        handled = true;
        return bindWin32ProviderCall("MW", symbolName, bridge,
            [](auto& frame) -> core::Status {
                if (frame.generalPurpose[0] != 0) {
                    auto* observerOut = writableGuestBytes(
                        frame, frame.generalPurpose[0], sizeof(uint64_t));
                    if (observerOut == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "Metal observer output is not writable");
                    }
                    const uint64_t nilObserver = 0;
                    std::memcpy(observerOut, &nilObserver, sizeof(nilObserver));
                }
                const uint64_t array = win32FoundationEmptyArray();
                if (array == 0) {
                    return core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "Metal device array allocation failed");
                }
                frame.generalPurpose[0] = array;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "MTLRemoveDeviceObserver") {
        handled = true;
        return bindWin32ProviderCall("MW", symbolName, bridge,
            [](auto& frame) -> core::Status {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail
#endif
