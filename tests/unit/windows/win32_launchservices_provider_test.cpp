// Mosaic — Win32 LaunchServices/CoreServices/UTType/Apple-support provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32AppleFrameworkSupportProvider.h"
#include "windows/Win32CoreFoundationRuntime.h"
#include "windows/Win32CoreServicesProvider.h"
#include "windows/Win32FoundationRuntime.h"
#include "windows/Win32UniformTypeIdentifiersProvider.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/DarwinBridgeABI.h>
#include <mosaic/objc/RuntimeBridge.h>

namespace {

void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}

std::string readCoreFoundationSlotString(uint64_t slotAddress) {
    require(slotAddress != 0, "CFString data slot is non-null");
    uint64_t object = 0;
    std::memcpy(&object, reinterpret_cast<const void*>(slotAddress),
                sizeof(object));
    require(object != 0, "CFString data slot holds a string object");
    std::string text;
    require(mosaic::runtime::detail::win32CoreFoundationCFStringValue(
                object, text),
            "CFString data slot decodes as UTF-8");
    return text;
}

struct RawCMTime {
    int64_t value;
    int32_t timescale;
    uint32_t flags;
    int64_t epoch;
};

}  // namespace

int main() {
    namespace runtime = mosaic::runtime::detail;
    namespace exec = mosaic::exec;
    namespace objc = mosaic::objc;

    require(runtime::isWin32CoreServicesInstallName("@rpath/MJ.framework/MJ"),
            "MJ is recognized as CoreServices");
    require(runtime::isWin32AppleFrameworkSupportInstallName(
                "/System/Library/Frameworks/CoreMedia.framework/CoreMedia"),
            "CoreMedia resolves through apple-support");
    require(runtime::isWin32AppleFrameworkSupportInstallName(
                "/System/Library/Frameworks/CoreLocation.framework/CoreLocation"),
            "CoreLocation resolves through apple-support");
    require(runtime::isWin32AppleFrameworkSupportInstallName(
                "/System/Library/Frameworks/AVFAudio.framework/AVFAudio"),
            "AVFAudio resolves through apple-support");
    require(runtime::isWin32AppleFrameworkSupportInstallName(
                "/System/Library/Frameworks/Network.framework/Network"),
            "Network resolves through apple-support");

    // ---- CoreServices/LaunchServices data exports -------------------------
    constexpr std::array<std::string_view, 17> kSpotlightAttributes{{
        "_kMDItemAudioChannelCount", "_kMDItemAuthors", "_kMDItemCodecs",
        "_kMDItemColorSpace", "_kMDItemDescription", "_kMDItemDurationSeconds",
        "_kMDItemHasAlphaChannel", "_kMDItemKeywords", "_kMDItemNumberOfPages",
        "_kMDItemPageHeight", "_kMDItemPageWidth", "_kMDItemPixelHeight",
        "_kMDItemPixelWidth", "_kMDItemResolutionHeightDPI",
        "_kMDItemResolutionWidthDPI", "_kMDItemSubject", "_kMDItemTitle"}};
    for (const auto symbol : kSpotlightAttributes) {
        uint64_t slot = 0;
        bool handled = false;
        const auto status =
            runtime::resolveWin32CoreServicesDataSymbol(symbol, slot, handled);
        require(static_cast<bool>(status) && handled && slot != 0,
                "Spotlight attribute resolves to a data slot");
        const std::string expected(symbol.substr(1));
        require(readCoreFoundationSlotString(slot) == expected,
                "Spotlight attribute CFString value matches its attribute name");
        uint64_t repeated = 0;
        bool repeatedHandled = false;
        require(runtime::resolveWin32CoreServicesDataSymbol(
                    symbol, repeated, repeatedHandled) &&
                    repeatedHandled && repeated == slot,
                "Spotlight attribute slot is stable across calls");
    }

    for (const auto symbol : {"_kMDItemPath", "_kMDItemLastUsedDate"}) {
        uint64_t slot = 0;
        bool handled = false;
        require(runtime::resolveWin32CoreServicesDataSymbol(
                    symbol, slot, handled) &&
                    handled && slot != 0,
                "existing Spotlight attribute remains resolvable");
        std::string expected(symbol);
        expected.erase(0, 1);
        require(readCoreFoundationSlotString(slot) == expected,
                "existing Spotlight attribute value remains canonical");
    }

    {
        uint64_t slot = 0;
        bool handled = false;
        require(runtime::resolveWin32CoreServicesDataSymbol(
                    "__kLSOpenOptionLaunchStdInPathKey", slot, handled) &&
                    handled && slot != 0,
                "LaunchServices stdin option key resolves to a data slot");
        require(readCoreFoundationSlotString(slot) ==
                    "_kLSOpenOptionLaunchStdInPathKey",
                "LaunchServices stdin option key value is stable");
    }

    {
        for (const auto& [symbol, value] : std::array<
                 std::pair<std::string_view, std::string_view>, 9>{{
                 {"_NSMetadataItemFSNameKey", "kMDItemFSName"},
                 {"_NSMetadataItemAcquisitionMakeKey",
                  "kMDItemAcquisitionMake"},
                 {"_NSMetadataItemWhereFromsKey", "kMDItemWhereFroms"},
                 {"_kMDItemFSName", "kMDItemFSName"},
                 {"_kMDItemFSSize", "kMDItemFSSize"},
                 {"_kUTTypeText", "public.text"},
                 {"_kUTTypeRTFD", "com.apple.rtfd"},
                 {"_kUTTypeUTF16ExternalPlainText",
                  "public.utf16-external-plain-text"},
                 {"_kUTTypePICT", "com.apple.pict"},
             }}) {
            uint64_t slot = 0;
            bool handled = false;
            require(runtime::resolveWin32CoreServicesDataSymbol(
                        symbol, slot, handled) &&
                        handled && slot != 0,
                    "metadata/UTType constant resolves to a CFString slot");
            require(readCoreFoundationSlotString(slot) == value,
                    "metadata/UTType CFString value matches Apple's identifier");
        }
        uint64_t privateSlot = 0;
        bool privateHandled = false;
        require(runtime::resolveWin32CoreServicesDataSymbol(
                    "__kLSActivationTokenIsRequestorPrivilegedKey",
                    privateSlot, privateHandled) &&
                    privateHandled && privateSlot != 0,
                "private LaunchServices key resolves to a placeholder slot");
        uint64_t privateValue = 1;
        std::memcpy(&privateValue,
                    reinterpret_cast<const void*>(privateSlot),
                    sizeof(privateValue));
        require(privateValue == 0,
                "unpublished LaunchServices key slots stay fail-closed NULL");
    }

    {
        uint64_t unknownSlot = 0;
        bool unknownHandled = true;
        require(runtime::resolveWin32CoreServicesDataSymbol(
                    "_kMDItemNotARealKey", unknownSlot, unknownHandled) &&
                    !unknownHandled && unknownSlot == 0,
                "unknown CoreServices data symbols stay fail-closed");
    }

    // ---- LaunchServices classes -------------------------------------------
    {
        uint64_t databaseClass = 0;
        bool handled = false;
        require(runtime::resolveWin32CoreServicesDataSymbol(
                    "_OBJC_CLASS_$_LSDatabaseContext", databaseClass,
                    handled) &&
                    handled && databaseClass != 0,
                "LSDatabaseContext class resolves");
        require(databaseClass == reinterpret_cast<uint64_t>(
                                    objc::nativeClass("LSDatabaseContext")),
                "LSDatabaseContext class identity is owned by libobjc2");

        uint64_t databaseMetaclass = 0;
        handled = false;
        require(runtime::resolveWin32CoreServicesDataSymbol(
                    "_OBJC_METACLASS_$_LSDatabaseContext", databaseMetaclass,
                    handled) &&
                    handled && databaseMetaclass != 0 &&
                    databaseMetaclass != databaseClass,
                "LSDatabaseContext metaclass resolves distinctly");
    }

    // ---- CoreServices key bindings ----------------------------------------
    exec::AArch64HostCallBridge bridge;
    auto executor = exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");

    std::array<uint8_t, 4096> scratch{};
    const auto foundationData = runtime::win32FoundationRuntimeData();
    auto memory = std::vector<exec::AArch64GuestMemoryRegion>{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(),
         scratch.size(),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
        {foundationData.stringArenaAddress,
         reinterpret_cast<uint8_t*>(foundationData.stringArenaAddress),
         foundationData.stringArenaSize, exec::GuestMemoryAccess::Read}};

    auto invokeBound = [&](uint64_t entry, std::array<uint64_t, 8> args) {
        memory[0] = bridge.memoryRegion();
        exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.serviceDispatcher = &bridge;
        exec::AArch64GuestCallResult result;
        const auto status = executor->invoke(call, memory, result);
        if (!status) std::cerr << "guest invoke: " << status.message << '\n';
        require(static_cast<bool>(status),
                "provider trampoline executes through Dynarmic");
        return result.x0;
    };

    auto invokeCoreServices = [&](std::string_view symbol,
                                  std::array<uint64_t, 8> args) {
        uint64_t entry = 0;
        bool handled = false;
        const auto status = runtime::bindWin32CoreServicesProviderSymbol(
            symbol, bridge, entry, handled);
        require(static_cast<bool>(status) && handled && entry != 0,
                "CoreServices symbol binds");
        return invokeBound(entry, args);
    };

    {
        const uint64_t eventStream = invokeCoreServices(
            "_FSEventStreamCreate", {0, 0x1111, 0x2222, 0x3333, 0, 0});
        require(eventStream != 0,
                "FSEventStreamCreate returns a stable stream handle");
        require(invokeCoreServices("_FSEventStreamStart", {eventStream}) == 1,
                "FSEventStreamStart activates a valid stream");
        const uint64_t beforeFlush =
            invokeCoreServices("_FSEventStreamGetLatestEventId", {eventStream});
        require(invokeCoreServices("_FSEventStreamFlushAsync", {eventStream}) ==
                    0,
                "FSEventStreamFlushAsync succeeds");
        require(invokeCoreServices("_FSEventStreamGetLatestEventId",
                                   {eventStream}) >= beforeFlush,
                "FSEventStreamFlushAsync preserves a coherent event id");
        invokeCoreServices("_FSEventStreamStop", {eventStream});
        invokeCoreServices("_FSEventStreamInvalidate", {eventStream});
        invokeCoreServices("_FSEventStreamRelease", {eventStream});
    }

    {
        const uint64_t result = invokeCoreServices(
            "_LSFindApplicationForInfo", {0, 0, 0, 0, 0});
        require(static_cast<int32_t>(result) == -10814,
                "LSFindApplicationForInfo reports kLSApplicationNotFoundErr");
    }

    // ---- UniformTypeIdentifiers -------------------------------------------
    const auto utiData = runtime::win32UniformTypeIdentifiersRuntimeData();
    memory.push_back({utiData.address,
                      reinterpret_cast<uint8_t*>(utiData.address),
                      utiData.size, exec::GuestMemoryAccess::Read});

    auto resolveUtiSlot = [&](std::string_view symbol) {
        uint64_t slot = 0;
        bool handled = false;
        const auto status = runtime::resolveWin32UniformTypeIdentifiersSymbol(
            symbol, slot, handled);
        require(static_cast<bool>(status) && handled && slot != 0,
                "UniformTypeIdentifiers symbol resolves");
        return slot;
    };
    auto readSlotToken = [](uint64_t slot) {
        uint64_t token = 0;
        std::memcpy(&token, reinterpret_cast<const void*>(slot),
                    sizeof(token));
        return token;
    };
    auto utiIdentifier = [&](uint64_t objectToken) {
        exec::AArch64GuestServiceCallFrame frame;
        frame.generalPurpose[0] = objectToken;
        frame.generalPurpose[1] = objc::internSelector("identifier");
        frame.memory = memory;
        bool handled = false;
        const auto status =
            runtime::dispatchWin32UniformTypeIdentifiersMessage(frame, handled);
        require(static_cast<bool>(status) && handled,
                "UTType identifier message is handled");
        std::string text;
        require(runtime::win32FoundationStringValue(
                    frame, frame.generalPurpose[0], text),
                "UTType identifier is an NSString");
        return text;
    };

    for (const auto& [symbol, identifier] :
         std::array<std::pair<std::string_view, std::string_view>, 5>{{
             {"_UTTypeHTML", "public.html"},
             {"_UTTypeCHeader", "public.c-header"},
             {"_UTTypeFileURL", "public.file-url"},
             {"_UTTypeObjectiveCSource", "public.objective-c-source"},
             {"_UTTypeApplication", "com.apple.application"},
         }}) {
        const uint64_t slot = resolveUtiSlot(symbol);
        const uint64_t objectToken = readSlotToken(slot);
        require(objectToken != 0, "UTType constant slot holds an object");
        require(utiIdentifier(objectToken) == std::string(identifier),
                "UTType constant identifier matches UTCoreTypes.h");
    }

    for (const auto symbol :
         {"__UTTypeDevice", "__UTTagClassDeviceModelCode"}) {
        const uint64_t slot = resolveUtiSlot(symbol);
        require(readSlotToken(slot) == 0,
                "unpublished private UTI constant uses a NULL placeholder slot");
        uint64_t repeated = 0;
        bool repeatedHandled = false;
        require(runtime::resolveWin32UniformTypeIdentifiersSymbol(
                    symbol, repeated, repeatedHandled) &&
                    repeatedHandled && repeated == slot,
                "private UTI placeholder slot is stable");
    }

    // ---- Apple framework support data exports -----------------------------
    auto bindAppleSupport = [&](std::string_view installName,
                                std::string_view symbol) {
        uint64_t address = 0;
        bool handled = false;
        const auto status = runtime::bindWin32AppleFrameworkSupportSymbol(
            installName, symbol, bridge, address, handled);
        require(static_cast<bool>(status) && handled && address != 0,
                "apple-support symbol binds");
        return address;
    };

    constexpr std::string_view kCoreMediaInstall =
        "/System/Library/Frameworks/CoreMedia.framework/CoreMedia";
    const auto readCMTime = [&](std::string_view symbol) {
        const uint64_t address = bindAppleSupport(kCoreMediaInstall, symbol);
        RawCMTime time{};
        std::memcpy(&time, reinterpret_cast<const void*>(address),
                    sizeof(time));
        return time;
    };
    {
        const RawCMTime zero = readCMTime("_kCMTimeZero");
        require(zero.value == 0 && zero.timescale == 1 &&
                    zero.flags == 1 && zero.epoch == 0,
                "kCMTimeZero has the documented valid zero CMTime layout");
        const RawCMTime invalid = readCMTime("_kCMTimeInvalid");
        require(invalid.value == 0 && invalid.timescale == 0 &&
                    invalid.flags == 0 && invalid.epoch == 0,
                "kCMTimeInvalid is all zero");
        const RawCMTime indefinite = readCMTime("_kCMTimeIndefinite");
        require(indefinite.flags == (1U | (1U << 4)),
                "kCMTimeIndefinite sets the documented valid+indefinite flags");
        const RawCMTime infinity =
            readCMTime("_kCMTimePositiveInfinity");
        require(infinity.flags == (1U | (1U << 2)),
                "kCMTimePositiveInfinity sets the documented valid+infinity flags");
    }

    constexpr std::string_view kCoreLocationInstall =
        "/System/Library/Frameworks/CoreLocation.framework/CoreLocation";
    {
        const uint64_t accuracySlot = bindAppleSupport(
            kCoreLocationInstall, "_kCLLocationAccuracyBestForNavigation");
        double accuracy = 0.0;
        std::memcpy(&accuracy, reinterpret_cast<const void*>(accuracySlot),
                    sizeof(accuracy));
        require(accuracy == -2.0,
                "kCLLocationAccuracyBestForNavigation is -2.0");
        const uint64_t domainSlot =
            bindAppleSupport(kCoreLocationInstall, "_kCLErrorDomain");
        require(readCoreFoundationSlotString(domainSlot) == "kCLErrorDomain",
                "kCLErrorDomain carries its published domain string");
    }

    {
        const uint64_t slot = bindAppleSupport(
            "/System/Library/Frameworks/AVFAudio.framework/AVFAudio",
            "_AVAudioSessionCategoryPlayback");
        require(readCoreFoundationSlotString(slot) ==
                    "AVAudioSessionCategoryPlayback",
                "AVAudioSessionCategoryPlayback carries its documented value");
    }

    {
        uint64_t entry = 0;
        bool handled = false;
        const auto status = runtime::bindWin32AppleFrameworkSupportSymbol(
            "/System/Library/Frameworks/Network.framework/Network",
            "_nw_path_get_status", bridge, entry, handled);
        require(static_cast<bool>(status) && handled && entry != 0,
                "nw_path_get_status binds through apple-support");
        require(invokeBound(entry, {0, 0, 0, 0, 0, 0, 0, 0}) == 0,
                "nw_path_get_status reports nw_path_status_invalid");
    }

    {
        const uint64_t slot = bindAppleSupport(
            "/System/Library/Frameworks/CoreImage.framework/CoreImage",
            "_kCIInputImageKey");
        require(readSlotToken(slot) == 0,
                "CoreImage key uses a fail-closed NULL data slot");
    }

    std::cout << "Win32 LaunchServices/CoreServices provider contracts passed\n";
    return 0;
}
