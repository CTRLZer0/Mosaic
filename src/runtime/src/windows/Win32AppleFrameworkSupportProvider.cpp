// Mosaic - Win32 compatibility for host-forwarded macOS private frameworks.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32AppleFrameworkSupportProvider.h"

#if defined(_WIN32)

#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr size_t kArenaSize = 64U * 1024U;

struct State {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, kArenaSize> arena{};
    size_t offset = 0;
    std::unordered_map<std::string, uint64_t> dataSlots;

    uint64_t allocate(size_t size, size_t alignment = 8) {
        const size_t aligned = (offset + alignment - 1U) & ~(alignment - 1U);
        if (aligned > arena.size() || size > arena.size() - aligned) return 0;
        auto* pointer = arena.data() + aligned;
        std::memset(pointer, 0, size);
        offset = aligned + size;
        return reinterpret_cast<uint64_t>(pointer);
    }

    uint64_t stringConstantSlot(std::string_view key,
                                std::string_view value) {
        const std::string mapKey(key);
        if (const auto found = dataSlots.find(mapKey); found != dataSlots.end()) {
            return found->second;
        }
        const uint64_t stringObject =
            win32CoreFoundationCreateString(value, true);
        const uint64_t slot = allocate(8, 8);
        if (slot == 0) return 0;
        std::memcpy(reinterpret_cast<void*>(slot), &stringObject,
                    sizeof(stringObject));
        dataSlots.emplace(mapKey, slot);
        return slot;
    }
};

State& state() {
    static State value;
    return value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

std::string_view baseInstallName(std::string_view installName) {
    const auto slash = installName.find_last_of("/\\");
    return slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
}

}  // namespace

bool isWin32AppleFrameworkSupportInstallName(
    std::string_view installName) noexcept {
    const auto base = baseInstallName(installName);
    return base == "CrashReporterSupport" || base == "Network" ||
           base == "MCAN" || base == "kperf" || base == "ktrace" ||
           base == "LoggingSupport" || base == "PlugInKit" ||
           base == "StreamingZip" || base == "QuickLook" ||
           base == "DataDetectorsCore" || base == "MobileGestalt" ||
           base == "libMobileGestalt.dylib" || base == "NetworkStatistics" ||
           base == "CoreImage";
}

Win32AppleFrameworkSupportRuntimeData
win32AppleFrameworkSupportRuntimeData() noexcept {
    auto& value = state();
    return {reinterpret_cast<uint64_t>(value.arena.data()), value.arena.size()};
}

core::Status bindWin32AppleFrameworkSupportSymbol(
    std::string_view installName, std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge, uint64_t& guestAddress,
    bool& handled) {
    handled = true;
    const std::string symbol(bareSymbol(symbolName));
    const auto framework = baseInstallName(installName);

    // Objective-C class identities declared by these frameworks.
    constexpr std::string_view kClassPrefix = "OBJC_CLASS_$_";
    constexpr std::string_view kMetaClassPrefix = "OBJC_METACLASS_$_";
    if (symbol.starts_with(kClassPrefix) || symbol.starts_with(kMetaClassPrefix)) {
        const bool metaclass = symbol.starts_with(kMetaClassPrefix);
        const std::string className = symbol.substr(
            (metaclass ? kMetaClassPrefix : kClassPrefix).size());
        void* cls = nullptr;
        auto status = objc::ensureWindowsHostClass(className, "NSObject", cls);
        if (!status) return status;
        if (metaclass) cls = objc::nativeMetaClass(className);
        guestAddress = reinterpret_cast<uint64_t>(cls);
        return core::Status::ok();
    }

    // Data constants exposed as CFString pointer slots.
    const bool isStringConstant =
        symbol == "QLSeamlessOpeningDisplayStateScreenFrameKey" ||
        symbol == "QLSeamlessOpeningDisplayStateScrollKey" ||
        symbol == "PKIdentifierAttribute" ||
        symbol == "kSZArchiverOptionNoCentralDirectory" ||
        symbol == "kSZArchiverOptionNoSeekOutput" ||
        symbol == "kCIContextCacheIntermediates" ||
        symbol == "kCIImageColorSpace" ||
        symbol.starts_with("kNStat");
    if (isStringConstant) {
        std::lock_guard lock(state().mutex);
        guestAddress = state().stringConstantSlot(symbol, symbol);
        if (guestAddress == 0) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "apple-support data arena is full");
        }
        return core::Status::ok();
    }

    if (symbol == "kCIFormatBGRA8") {
        std::lock_guard lock(state().mutex);
        guestAddress = state().allocate(8, 8);
        return core::Status::ok();
    }
    if (framework == "CoreImage") {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "kperf" ||
        (symbol.starts_with("kperf_") || symbol.starts_with("kpc_"))) {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "ktrace") {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "LoggingSupport" && symbol == "OSLogLookupPathWithUUID") {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "StreamingZip") {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "QuickLook" || framework == "DataDetectorsCore") {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [framework, symbol](auto& frame) {
                if (framework == "DataDetectorsCore" &&
                    symbol == "DDResultGetRange") {
                    frame.generalPurpose[0] = 0;
                    frame.generalPurpose[1] = 0;
                } else if (framework == "DataDetectorsCore" &&
                           symbol == "DDScannerCreateWithType") {
                    std::lock_guard lock(state().mutex);
                    frame.generalPurpose[0] = state().allocate(16, 8);
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "NetworkStatistics") {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [symbol](auto& frame) {
                if (symbol == "NStatManagerCreate") {
                    std::lock_guard lock(state().mutex);
                    frame.generalPurpose[0] = state().allocate(16, 8);
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "MobileGestalt" ||
        framework == "libMobileGestalt.dylib") {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [symbol](auto& frame) -> core::Status {
                if (symbol == "MGCopyAnswer") {
                    std::string key;
                    (void)win32CoreFoundationStringValue(frame, frame.generalPurpose[0], key);
                    const auto valueFor = [&]() -> std::string_view {
                        if (key.find("UniqueDeviceID") != std::string::npos)
                            return "00000000-0000-4000-8000-000000000001";
                        if (key.find("UserAssignedDeviceName") != std::string::npos)
                            return "Mosaic";
                        if (key.find("BuildVersion") != std::string::npos)
                            return "27C";
                        if (key.find("ProductVersion") != std::string::npos)
                            return "27.3";
                        if (key.find("MarketingSOCName") != std::string::npos)
                            return "Apple M2";
                        if (key.find("ProductType") != std::string::npos ||
                            key.find("HWModel") != std::string::npos ||
                            key.find("Hardware") != std::string::npos)
                            return "Mac14,2";
                        return "Mosaic";
                    }();
                    frame.generalPurpose[0] =
                        win32CoreFoundationCreateString(valueFor, false);
                    return core::Status::ok();
                }
                if (symbol.starts_with("MobileGestalt_copy_")) {
                    std::string_view value = "Mosaic";
                    if (symbol.find("buildVersion") != std::string::npos ||
                        symbol.find("productVersion") != std::string::npos)
                        value = "27.3";
                    else if (symbol.find("supplementalBuildVersion") != std::string::npos)
                        value = "27C";
                    else if (symbol.find("uniqueDeviceID") != std::string::npos)
                        value = "00000000-0000-4000-8000-000000000001";
                    else if (symbol.find("marketingSOCName") != std::string::npos)
                        value = "Apple M2";
                    else if (symbol.find("productType") != std::string::npos ||
                             symbol.find("hwModel") != std::string::npos ||
                             symbol.find("hardwarePlatform") != std::string::npos ||
                             symbol.find("physicalHardwareName") != std::string::npos)
                        value = "Mac14,2";
                    else if (symbol.find("userAssignedDeviceName") != std::string::npos)
                        value = "Mosaic";
                    frame.generalPurpose[0] =
                        win32CoreFoundationCreateString(value, false);
                    return core::Status::ok();
                }
                if (symbol == "MobileGestalt_get_cpuType") {
                    frame.generalPurpose[0] = 0x0100000cU;
                    return core::Status::ok();
                }
                if (symbol == "MobileGestalt_get_cpuSubType") {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "MobileGestalt_get_current_device") {
                    std::lock_guard lock(state().mutex);
                    frame.generalPurpose[0] = state().allocate(16, 8);
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }

    if (framework == "CrashReporterSupport") {
        if (symbol == "CRCopySanitizedPath") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    std::string path;
                    if (frame.generalPurpose[0] != 0 &&
                        win32CoreFoundationStringValue(
                            frame, frame.generalPurpose[0], path)) {
                        frame.generalPurpose[0] =
                            win32CoreFoundationCreateString(path, false);
                    }
                    return core::Status::ok();
                }, guestAddress);
        }
        if (symbol == "CRDisableCrashReporting") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }, guestAddress);
        }
    }
    if (framework == "Network") {
        if (symbol == "nw_array_create" || symbol == "nw_frame_create") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    std::lock_guard lock(state().mutex);
                    frame.generalPurpose[0] = state().allocate(32, 16);
                    return core::Status::ok();
                }, guestAddress);
        }
    }
    if (framework == "MCAN") {
        if (symbol == "AnalyticsSendEvent") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }, guestAddress);
        }
    }

    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
