// Mosaic - Win32 compatibility for host-forwarded macOS private frameworks.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32AppleFrameworkSupportProvider.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32FoundationRuntime.h"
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

core::Status allocateAppleSupportSlot(size_t size, size_t alignment,
                                      std::string_view label,
                                      uint64_t& guestAddress) {
    std::lock_guard lock(state().mutex);
    guestAddress = state().allocate(size, alignment);
    if (guestAddress == 0) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   std::string(label) + " data arena is full");
    }
    return core::Status::ok();
}

core::Status allocateAppleSupportStringSlot(std::string_view symbol,
                                            std::string_view value,
                                            uint64_t& guestAddress) {
    std::lock_guard lock(state().mutex);
    guestAddress = state().stringConstantSlot(symbol, value);
    if (guestAddress == 0) {
        return core::Status::error(
            core::StatusCode::ResourceExhausted,
            "apple-support string data arena is full");
    }
    return core::Status::ok();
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
           base == "CoreImage" || base == "CryptoTokenKit" ||
           base == "CoreLocation" || base == "NX" ||
           base == "AppleSystemInfo" || base == "MASI" ||
           base == "AssertionServices" || base == "MARS" ||
           base == "CoreAnalytics" || base == "MCAN" ||
           base == "DiskArbitration" || base == "M4" ||
           base == "DiskImages" || base == "MDI" ||
           base == "CoreData" || base == "AssetCacheServices" ||
           base == "MACS" || base == "DiskManagement" ||
           base == "MDM" || base == "SystemPolicy" ||
           base == "SecurityFoundation" || base == "MSF" ||
           base == "IconServices" || base == "MIS" ||
           base == "Accelerate" || base == "CoreVideo" || base == "MV" ||
           base == "UniversalAccess" || base == "MUA" ||
           base == "libspindump.dylib" ||
           base == "RemoteServiceDiscovery" || base == "MRS" ||
           base == "NaturalLanguage" || base == "CoreMedia" ||
           base == "AVFoundation" || base == "libCoreEntitlements.dylib" ||
           base == "DiagnosticExtensions" || base == "Carbon" ||
           base == "M2" || base == "UserNotifications" ||
           base == "CoreML" || base == "MLAssetIO" ||
           base == "OSAnalytics" || base == "MOA" ||
           base == "libpmenergy.dylib" || base == "MF" ||
           base == "libpmsample.dylib" || base == "MG" ||
           base == "TCC" || base == "login" || base == "MLOGIN" ||
           base == "SoftLinking" || base == "MSL" ||
           base == "AuthKit" || base == "AudioToolbox" ||
           base == "AVFAudio" || base == "QuickLookUI" ||
           base == "MQL" || base == "SignpostSupport" ||
           base == "MSP" || base == "SecurityInterface" ||
           base == "MB" || base == "AVKit";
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
        if (!metaclass && className == "DMManager") {
            // DiskManagement.framework is private to macOS; mirror the
            // conservative iPad-compatible surface from the compatibility shim.
            for (const auto& [selector, types] :
                 std::initializer_list<std::pair<std::string_view,
                                                 std::string_view>>{
                     {"setDefaultDASession:", "v@:^v"},
                     {"done", "v@:"},
                     {"copyRootDisk:", "@@:^@"},
                     {"copyDiskForPath:error:", "@@:@^@"},
                     {"isOnSameWholeDiskAsRoot:error:", "B@:^v^@"},
                     {"isAppleDiskImage:error:", "B@:^v^@"},
                     {"isNetworkDisk:error:", "B@:^v^@"},
                     {"isSolidStateDisk:error:", "B@:^v^@"},
                     {"isInternalDisk:error:", "B@:^v^@"}}) {
                status = objc::addWindowsHostMethodStub(
                    cls, false, objc::internSelector(selector), types, false);
                if (!status) return status;
            }
        }
        objc::markWindowsHostCompatibilityStubClass(
            metaclass ? reinterpret_cast<void*>(objc::nativeClass(className)) : cls);
        if (metaclass) cls = objc::nativeMetaClass(className);
        guestAddress = reinterpret_cast<uint64_t>(cls);
        return core::Status::ok();
    }

    const auto coreVideoConstant = [&]() -> std::string_view {
        static constexpr std::pair<std::string_view, std::string_view>
            kCoreVideoConstants[] = {
                {"kCVImageBufferChromaLocation_Bottom", "Bottom"},
                {"kCVImageBufferChromaLocation_BottomLeft", "BottomLeft"},
                {"kCVImageBufferChromaLocation_Center", "Center"},
                {"kCVImageBufferChromaLocation_DV420", "DV 4:2:0"},
                {"kCVImageBufferChromaLocation_Left", "Left"},
                {"kCVImageBufferChromaLocation_Top", "Top"},
                {"kCVImageBufferChromaLocation_TopLeft", "TopLeft"},
                {"kCVImageBufferColorPrimariesKey",
                 "CVImageBufferColorPrimaries"},
                {"kCVImageBufferColorPrimaries_ITU_R_709_2", "ITU_R_709_2"},
                {"kCVImageBufferYCbCrMatrixKey", "CVImageBufferYCbCrMatrix"},
                {"kCVImageBufferYCbCrMatrix_ITU_R_601_4", "ITU_R_601_4"},
                {"kCVPixelBufferBytesPerRowAlignmentKey",
                 "BytesPerRowAlignment"},
                {"kCVPixelBufferHeightKey", "Height"},
                {"kCVPixelBufferIOSurfacePropertiesKey",
                 "IOSurfaceProperties"},
                {"kCVPixelBufferOpenGLCompatibilityKey",
                 "OpenGLCompatibility"},
                {"kCVPixelBufferOpenGLTextureCacheCompatibilityKey",
                 "OpenGLTextureCacheCompatibility"},
                {"kCVPixelBufferPixelFormatTypeKey", "PixelFormatType"},
                {"kCVPixelBufferPlaneAlignmentKey", "PlaneAlignment"},
                {"kCVPixelBufferPoolMaximumBufferAgeKey",
                 "MaximumBufferAge"},
                {"kCVPixelBufferWidthKey", "Width"},
                {"kCVPixelFormatComponentRange", "ComponentRange"},
                {"kCVPixelFormatComponentRange_FullRange", "FullRange"},
                {"kCVPixelFormatComponentRange_VideoRange", "VideoRange"},
                {"kCVPixelFormatComponentRange_WideRange", "WideRange"},
            };
        for (const auto& [name, value] : kCoreVideoConstants) {
            if (symbol == name) return value;
        }
        return {};
    };
    if (framework == "NaturalLanguage") {
        static constexpr std::pair<std::string_view, std::string_view>
            kNaturalLanguageConstants[] = {
                {"NLLanguageEnglish", "en"},
                {"NLLanguageFrench", "fr"},
                {"NLLanguageGerman", "de"},
                {"NLLanguageItalian", "it"},
                {"NLLanguagePortuguese", "pt"},
                {"NLLanguageRussian", "ru"},
                {"NLLanguageSimplifiedChinese", "zh-Hans"},
                {"NLLanguageSpanish", "es"},
                {"NLLanguageTurkish", "tr"},
                {"NLLanguageUndetermined", "und"},
                {"NLLanguageArabic", "ar"},
                {"NLLanguageBengali", "bn"},
                {"NLLanguageBulgarian", "bg"},
                {"NLLanguageCroatian", "hr"},
                {"NLLanguageCzech", "cs"},
                {"NLLanguageDanish", "da"},
                {"NLLanguageDutch", "nl"},
                {"NLLanguageFinnish", "fi"},
                {"NLLanguageGujarati", "gu"},
                {"NLLanguageHindi", "hi"},
                {"NLLanguageHungarian", "hu"},
                {"NLLanguageIndonesian", "id"},
                {"NLLanguageJapanese", "ja"},
                {"NLLanguageKannada", "kn"},
                {"NLLanguageKazakh", "kk"},
                {"NLLanguageKorean", "ko"},
                {"NLLanguageMalayalam", "ml"},
                {"NLLanguageMarathi", "mr"},
                {"NLLanguageNorwegian", "nb"},
                {"NLLanguagePolish", "pl"},
                {"NLLanguagePunjabi", "pa"},
                {"NLLanguageRomanian", "ro"},
                {"NLLanguageSlovak", "sk"},
                {"NLLanguageSwedish", "sv"},
                {"NLLanguageTamil", "ta"},
                {"NLLanguageTelugu", "te"},
                {"NLLanguageThai", "th"},
                {"NLLanguageUkrainian", "uk"},
                {"NLLanguageUrdu", "ur"},
                {"NLLanguageVietnamese", "vi"},
                {"NLTagSchemeLemma", "Lemma"},
                {"NLTagSchemeLexicalClass", "LexicalClass"},
                {"NLTagSchemeTokenType", "TokenType"},
                {"NLTagAdjective", "Adjective"},
                {"NLTagAdverb", "Adverb"},
                {"NLTagClassifier", "Classifier"},
                {"NLTagIdiom", "Idiom"},
                {"NLTagInterjection", "Interjection"},
                {"NLTagNoun", "Noun"},
                {"NLTagNumber", "Number"},
                {"NLTagOrganizationName", "OrganizationName"},
                {"NLTagOther", "Other"},
                {"NLTagOtherWord", "OtherWord"},
                {"NLTagPersonalName", "PersonalName"},
                {"NLTagPlaceName", "PlaceName"},
                {"NLTagPronoun", "Pronoun"},
                {"NLTagVerb", "Verb"},
                {"NLTagWord", "Word"},
            };
        const std::string constantKey(symbol);
        for (const auto& [name, value] : kNaturalLanguageConstants) {
            if (constantKey != name) continue;
            std::lock_guard lock(state().mutex);
            guestAddress = state().stringConstantSlot(symbol, value);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "NaturalLanguage data arena is full");
            }
            return core::Status::ok();
        }
    }
    if (framework == "CoreVideo" || framework == "MV") {
        if (const auto value = coreVideoConstant(); !value.empty()) {
            std::lock_guard lock(state().mutex);
            guestAddress = state().stringConstantSlot(symbol, value);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "CoreVideo data arena is full");
            }
            return core::Status::ok();
        }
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
        symbol == "TKClientTokenParameterForceSystemSession" ||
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
        // CoreImage attribute/option constants are data exports, not callable
        // entry points. Their literal values are not published in the SDK
        // headers, so expose fail-closed NULL data slots rather than a
        // trampoline address. Non-constant CoreImage symbols keep the existing
        // conservative zero-return service binding.
        if (symbol.starts_with("kCI") || symbol.starts_with("CIDetector")) {
            return allocateAppleSupportSlot(8, 8, "CoreImage", guestAddress);
        }
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "CryptoTokenKit") {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "AppleSystemInfo" || framework == "MASI") {
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [symbol](auto& frame) -> core::Status {
                if (symbol == "ASI_NumberOfCPUs") {
                    frame.generalPurpose[0] = std::max(
                        1U, std::thread::hardware_concurrency());
                    return core::Status::ok();
                }
                if (symbol == "ASI_PhysicalMemorySize") {
                    MEMORYSTATUSEX status{};
                    status.dwLength = sizeof(status);
                    frame.generalPurpose[0] =
                        GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
                    return core::Status::ok();
                }
                if (symbol == "ASI_BusSpeedInHz" ||
                    symbol == "ASI_CPUSpeedInHz") {
                    // Mosaic does not expose a synthetic host clock frequency;
                    // zero is the documented "unknown" value consumed by
                    // DVTFoundation's MHz conversion.
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "ASI_CopyComputerModelName" ||
                    symbol == "ASI_CopyFormattedSerialNumber" ||
                    symbol == "ASI_CopyCurrentCPUDescription") {
                    const char* value = "Mac14,2";
                    if (symbol == "ASI_CopyFormattedSerialNumber")
                        value = "Mosaic";
                    else if (symbol == "ASI_CopyCurrentCPUDescription")
                        value = "Apple M2";
                    frame.generalPurpose[0] = win32FoundationStringConstant(value);
                    return core::Status::ok();
                }
                if (symbol == "ASI_GetCurrentCPUDescriptionWithFormat") {
                    frame.generalPurpose[0] =
                        win32FoundationStringConstant("Apple M2");
                    return core::Status::ok();
                }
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
        if (symbol == "nw_path_get_status") {
            // Network.framework path monitoring is not modeled on Win32;
            // nw_path_status_invalid (0) is the documented status for an
            // unrecognized/NULL path object.
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }, guestAddress);
        }
    }
    if (framework == "MCAN" || framework == "CoreAnalytics") {
        if (symbol == "AnalyticsSendEvent" ||
            symbol == "AnalyticsSendEventLazy" ||
            symbol == "analytics_send_event_lazy") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }, guestAddress);
        }
    }
    if (framework == "AssertionServices" || framework == "MARS") {
        if (symbol == "BKSWatchdogAssertionCreateForPID") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    // No backend watchdog service exists on Win32; a null
                    // assertion is the documented capability-unavailable result.
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }, guestAddress);
        }
    }
    if (framework == "DiskArbitration" || framework == "M4") {
        if (symbol == "DADiskCopyDescription") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }, guestAddress);
        }
        if (symbol == "DASessionCreate") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = win32CoreFoundationCreateOpaque();
                    return core::Status::ok();
                }, guestAddress);
        }
        if (symbol == "DASessionScheduleWithRunLoop" ||
            symbol == "DASessionUnscheduleFromRunLoop") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }, guestAddress);
        }
    }
    if (framework == "UniversalAccess" || framework == "MUA") {
        if (symbol == "UACursorGetScale") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    const double scale = 1.0;
                    std::memcpy(frame.vectors[0].data(), &scale, sizeof(scale));
                    frame.vectors[0][1] = 0;
                    return core::Status::ok();
                }, guestAddress);
        }
    }
    if (framework == "AVFoundation") {
        static constexpr std::pair<std::string_view, std::string_view>
            kAVFoundationConstants[] = {
                {"AVMediaTypeVideo", "vide"},
                {"AVMediaTypeAudio", "soun"},
                {"AVFileTypeMPEG4", "public.mpeg-4"},
                {"AVFileTypeQuickTimeMovie", "com.apple.quicktime-movie"},
                {"AVFoundationErrorDomain", "AVFoundationErrorDomain"},
                {"AVLayerVideoGravityResizeAspect",
                 "AVLayerVideoGravityResizeAspect"},
                {"AVLayerVideoGravityResizeAspectFill",
                 "AVLayerVideoGravityResizeAspectFill"},
                {"AVPlayerItemDidPlayToEndTimeNotification",
                 "AVPlayerItemDidPlayToEndTimeNotification"},
                {"AVURLAssetPreferPreciseDurationAndTimingKey",
                 "AVURLAssetPreferPreciseDurationAndTimingKey"},
                {"AVVideoCodecKey", "AVVideoCodecKey"},
                {"AVVideoCodecTypeHEVC", "hvc1"},
                {"AVVideoWidthKey", "Width"},
                {"AVVideoHeightKey", "Height"},
                {"AVCaptureSessionPresetHigh", "AVCaptureSessionPresetHigh"},
                {"AVCaptureDeviceTypeBuiltInWideAngleCamera",
                 "AVCaptureDeviceTypeBuiltInWideAngleCamera"},
                {"AVCaptureDeviceTypeExternalUnknown",
                 "AVCaptureDeviceTypeExternalUnknown"},
            };
        const std::string constantKey(symbol);
        for (const auto& [name, value] : kAVFoundationConstants) {
            if (constantKey != name) continue;
            std::lock_guard lock(state().mutex);
            guestAddress = state().stringConstantSlot(symbol, value);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "AVFoundation data arena is full");
            }
            return core::Status::ok();
        }
    }
    if (framework == "CoreLocation" || framework == "NX") {
        if (symbol == "kCLErrorDomain") {
            return allocateAppleSupportStringSlot(symbol, "kCLErrorDomain",
                                                  guestAddress);
        }
        if (symbol == "kCLLocationAccuracyBestForNavigation") {
            // CoreLocation.h: kCLLocationAccuracyBestForNavigation is -2.
            constexpr double kBestForNavigation = -2.0;
            std::lock_guard lock(state().mutex);
            const uint64_t slot = state().allocate(sizeof(double), 8);
            if (slot == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "CoreLocation data arena is full");
            }
            std::memcpy(reinterpret_cast<void*>(slot), &kBestForNavigation,
                        sizeof(kBestForNavigation));
            guestAddress = slot;
            return core::Status::ok();
        }
    }
    if (framework == "CoreData") {
        // These CoreData metadata/option constants have no published literal
        // values in the SDK headers; keep the symbols linkable with NULL slots.
        if (symbol == "NSDeletedObjectsKey" ||
            symbol == "NSReadOnlyPersistentStoreOption" ||
            symbol == "NSXMLStoreType") {
            return allocateAppleSupportSlot(8, 8, "CoreData", guestAddress);
        }
    }
    if (framework == "IconServices" || framework == "MIS") {
        if (symbol == "kISPrimaryResourceKey") {
            return allocateAppleSupportSlot(8, 8, "IconServices",
                                            guestAddress);
        }
    }
    if (framework == "AuthKit") {
        if (symbol == "AKAppleIDAuthenticationErrorDomain") {
            return allocateAppleSupportSlot(8, 8, "AuthKit", guestAddress);
        }
    }
    if (framework == "CoreML") {
        static constexpr std::pair<std::string_view, std::string_view>
            kCoreMLConstants[] = {
                {"MLFeatureValueImageOptionCropAndScale", "CropAndScale"},
                {"MLModelCreatorDefinedKey", "MLModelCreatorDefinedKey"},
            };
        const std::string constantKey(symbol);
        for (const auto& [name, value] : kCoreMLConstants) {
            if (constantKey != name) continue;
            std::lock_guard lock(state().mutex);
            guestAddress = state().stringConstantSlot(symbol, value);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "CoreML data arena is full");
            }
            return core::Status::ok();
        }
    }
    if (framework == "MLAssetIO") {
        // MLAssetIO metadata keys are private constants without published
        // literal values in the SDK headers; keep them linkable with NULL
        // slots (they are not callable entry points).
        if (symbol == "MIOModelAuthorKey" ||
            symbol == "MIOModelCreatorDefinedKey" ||
            symbol == "MIOModelDescriptionKey" ||
            symbol == "MIOModelLicenseKey" ||
            symbol == "MIOModelVersionStringKey") {
            return allocateAppleSupportSlot(8, 8, "MLAssetIO", guestAddress);
        }
    }
    if (framework == "AVFAudio") {
        static constexpr std::pair<std::string_view, std::string_view>
            kAVFAudioStringConstants[] = {
                {"AVAudioSessionCategoryAmbient",
                 "AVAudioSessionCategoryAmbient"},
                {"AVAudioSessionCategoryPlayAndRecord",
                 "AVAudioSessionCategoryPlayAndRecord"},
                {"AVAudioSessionCategoryPlayback",
                 "AVAudioSessionCategoryPlayback"},
                {"AVAudioSessionInterruptionNotification",
                 "AVAudioSessionInterruptionNotification"},
                {"AVAudioSessionInterruptionTypeKey",
                 "AVAudioSessionInterruptionTypeKey"},
                {"AVAudioSessionMediaServicesWereResetNotification",
                 "AVAudioSessionMediaServicesWereResetNotification"},
                {"AVAudioSessionModeDefault", "AVAudioSessionModeDefault"},
                {"AVAudioSessionModeVideoChat",
                 "AVAudioSessionModeVideoChat"},
            };
        for (const auto& [name, value] : kAVFAudioStringConstants) {
            if (symbol != name) continue;
            return allocateAppleSupportStringSlot(symbol, value,
                                                  guestAddress);
        }
        if (symbol == "AVSpeechSynthesisVoiceIdentifierAlex") {
            // The actual voice identifier is system-configured; keep the
            // existing fail-closed NULL slot rather than fabricating one.
            return allocateAppleSupportSlot(8, 8, "AVFAudio", guestAddress);
        }
    }
    if (framework == "DiskArbitration" || framework == "M4") {
        if (symbol == "kDADiskDescriptionVolumePathKey") {
            std::lock_guard lock(state().mutex);
            guestAddress = state().stringConstantSlot(symbol, symbol);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "DiskArbitration data arena is full");
            }
            return core::Status::ok();
        }
    }
    if (framework == "TCC") {
        if (symbol.starts_with("kTCCService")) {
            std::lock_guard lock(state().mutex);
            guestAddress = state().stringConstantSlot(symbol, symbol);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "TCC data arena is full");
            }
            return core::Status::ok();
        }
    }
    if (framework == "OSAnalytics" || framework == "MOA") {
        if (symbol.starts_with("OSATransform")) {
            std::lock_guard lock(state().mutex);
            guestAddress = state().allocate(8, 8);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "OSAnalytics data arena is full");
            }
            return core::Status::ok();
        }
    }
    if (framework == "UserNotifications") {
        static constexpr std::pair<std::string_view, std::string_view>
            kUserNotificationConstants[] = {
                {"UNNotificationDefaultActionIdentifier",
                 "com.apple.UNNotificationDefaultActionIdentifier"},
                {"UNNotificationDismissActionIdentifier",
                 "com.apple.UNNotificationDismissActionIdentifier"},
            };
        const std::string constantKey(symbol);
        for (const auto& [name, value] : kUserNotificationConstants) {
            if (constantKey != name) continue;
            std::lock_guard lock(state().mutex);
            guestAddress = state().stringConstantSlot(symbol, value);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "UserNotifications data arena is full");
            }
            return core::Status::ok();
        }
    }
    if (framework == "Carbon" || framework == "M2") {
        if (symbol == "kHIToolboxVersionNumber") {
            return allocateAppleSupportSlot(8, 8, "Carbon", guestAddress);
        }
        if (symbol == "GetEventParameter" ||
            symbol == "GetMenuTrackingData") {
            handled = true;
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = static_cast<uint64_t>(
                        static_cast<int64_t>(-50));  // paramErr
                    return core::Status::ok();
                }, guestAddress);
        }
        handled = true;
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "libCoreEntitlements.dylib") {
        if (symbol == "CECRuntime" || symbol == "kCENoError") {
            std::lock_guard lock(state().mutex);
            const uint64_t slot = state().allocate(8, 8);
            if (slot == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "CoreEntitlements data arena is full");
            }
            if (symbol == "kCENoError") {
                const uint64_t noError = 1;
                std::memcpy(reinterpret_cast<void*>(slot), &noError,
                            sizeof(noError));
            }
            guestAddress = slot;
            return core::Status::ok();
        }
        handled = true;
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                // Fail closed: return a value other than kCENoError so callers
                // take their documented validation-failure path.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "CoreMedia") {
        if (symbol == "kCMTimeZero" || symbol == "kCMTimeInvalid" ||
            symbol == "kCMTimeIndefinite" ||
            symbol == "kCMTimePositiveInfinity" ||
            symbol == "kCMTimeNegativeInfinity") {
            // CMTime is { int64_t value; int32_t timescale; uint32_t flags;
            // int64_t epoch; } (CoreMedia/CMTime.h). The sentinel values use
            // the documented kCMTimeFlags_* bits.
            struct RawCMTime {
                int64_t value;
                int32_t timescale;
                uint32_t flags;
                int64_t epoch;
            };
            static_assert(sizeof(RawCMTime) == 24);
            constexpr uint32_t kValid = 1U << 0;
            constexpr uint32_t kPositiveInfinity = 1U << 2;
            constexpr uint32_t kNegativeInfinity = 1U << 3;
            constexpr uint32_t kIndefinite = 1U << 4;
            RawCMTime time{0, 0, 0, 0};
            if (symbol == "kCMTimeZero") {
                time.timescale = 1;
                time.flags = kValid;
            } else if (symbol == "kCMTimeIndefinite") {
                time.flags = kValid | kIndefinite;
            } else if (symbol == "kCMTimePositiveInfinity") {
                time.flags = kValid | kPositiveInfinity;
            } else if (symbol == "kCMTimeNegativeInfinity") {
                time.flags = kValid | kNegativeInfinity;
            }
            std::lock_guard lock(state().mutex);
            const uint64_t slot = state().allocate(sizeof(RawCMTime), 8);
            if (slot == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "CoreMedia data arena is full");
            }
            std::memcpy(reinterpret_cast<void*>(slot), &time, sizeof(time));
            guestAddress = slot;
            return core::Status::ok();
        }
        if (symbol.starts_with("k")) {
            std::lock_guard lock(state().mutex);
            guestAddress = state().allocate(64, 16);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "CoreMedia data arena is full");
            }
            return core::Status::ok();
        }
        handled = true;
        const std::string identity(symbolName);
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [identity](auto&) -> core::Status {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "CoreMedia API is not available on the Win32 host: " +
                        identity);
            }, guestAddress);
    }
    if (framework == "AVFoundation" ||
        framework == "UserNotifications" || framework == "CoreML" ||
        framework == "MLAssetIO" || framework == "AudioToolbox" ||
        framework == "AVFAudio" || framework == "QuickLookUI" ||
        framework == "MQL" || framework == "SignpostSupport" ||
        framework == "MSP" || framework == "SecurityInterface" ||
        framework == "MB") {
        handled = true;
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "NaturalLanguage") {
        handled = true;
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "libpmenergy.dylib" || framework == "MF" ||
        framework == "libpmsample.dylib" || framework == "MG" ||
        framework == "login" || framework == "MLOGIN" ||
        framework == "SoftLinking" || framework == "MSL") {
        handled = true;
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "TCC") {
        handled = true;
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                // TCCAccessPreflightResult denied (2): do not grant private
                // host services that do not exist on Win32.
                frame.generalPurpose[0] = 2;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "RemoteServiceDiscovery" || framework == "MRS") {
        handled = true;
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [](auto& frame) {
                // Typed empty remote-device discovery backend (matches the
                // registry contract): no remote devices or services exist.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (framework == "libspindump.dylib") {
        handled = true;
        const std::string identity(symbolName);
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [identity](auto&) -> core::Status {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "libspindump API is not available on the Win32 host: " +
                        identity);
            }, guestAddress);
    }
    if (framework == "Accelerate" || framework == "CoreVideo" ||
        framework == "MV") {
        handled = true;
        const std::string identity(symbolName);
        const std::string frameworkName(framework);
        return bindWin32ProviderCall("apple-support", symbolName, bridge,
            [identity, frameworkName](auto&) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    frameworkName +
                        " API is not available on the Win32 host: " + identity);
            }, guestAddress);
    }
    if (framework == "DiskImages" || framework == "MDI") {
        if (symbol == "DICopyStrError") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = win32FoundationStringConstant(
                        "Disk image attach is not available on this system");
                    return core::Status::ok();
                }, guestAddress);
        }
        if (symbol == "DIHLDiskImageAttach") {
            return bindWin32ProviderCall("apple-support", symbolName, bridge,
                [](auto& frame) {
                    frame.generalPurpose[0] = static_cast<uint64_t>(
                        static_cast<int64_t>(-1));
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
