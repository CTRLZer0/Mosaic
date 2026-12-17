// Mosaic - Win32 AppKit compatibility symbol provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32AppKitCompatProvider.h"

#if defined(_WIN32)

#include <array>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <unordered_map>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32FoundationRuntime.h"
#include "Win32ProviderBridge.h"

namespace mosaic::runtime::detail {
namespace {

struct AppKitCompatState {
    std::mutex mutex;
    std::unordered_map<std::string, uint64_t> slotAddresses;
    std::unordered_map<std::string, uint64_t> swiftDataSymbols;
};

AppKitCompatState& appKitCompatState() {
    static auto* value = new AppKitCompatState;
    return *value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

struct StringConstant {
    std::string_view symbol;
    std::string_view value;
};

constexpr StringConstant kAppKitStringConstants[] = {
#include "Win32AppKitStringConstants.inc"
};

bool dataSlot(std::string_view symbol, uint64_t value, uint64_t& address) {
    auto& state = appKitCompatState();
    std::lock_guard lock(state.mutex);
    const std::string key(symbol);
    if (const auto found = state.slotAddresses.find(key);
        found != state.slotAddresses.end()) {
        address = found->second;
        return true;
    }
    auto* slot = new (std::nothrow) uint64_t(value);
    if (slot == nullptr) return false;
    address = reinterpret_cast<uint64_t>(slot);
    mosaic::exec::registerHostReadableRange(address, sizeof(uint64_t));
    mosaic::exec::registerHostWritableRange(address, sizeof(uint64_t));
    state.slotAddresses.emplace(key, address);
    return true;
}

bool isSwiftDataSymbol(std::string_view symbol) {
    static constexpr std::string_view kDataSuffixes[] = {
        "Mp", "Mn", "Mc", "MF", "Tn", "PTl", "WP", "VP", "vpMV", "ML",
        "ON", "VN", "MQ"};
    for (const auto suffix : kDataSuffixes) {
        if (symbol.ends_with(suffix)) return true;
    }
    return false;
}

uint64_t swiftDataSymbol(std::string_view symbol) {
    auto& state = appKitCompatState();
    std::lock_guard lock(state.mutex);
    const std::string key(symbol);
    if (const auto found = state.swiftDataSymbols.find(key);
        found != state.swiftDataSymbols.end()) {
        return found->second;
    }
    constexpr size_t kDescriptorSize = 128;
    auto* block = new (std::nothrow) uint8_t[kDescriptorSize]();
    if (block == nullptr) return 0;
    const uint64_t address = reinterpret_cast<uint64_t>(block);
    mosaic::exec::registerHostReadableRange(address, kDescriptorSize);
    mosaic::exec::registerHostWritableRange(address, kDescriptorSize);
    state.swiftDataSymbols.emplace(key, address);
    return address;
}

bool appKitStringValue(std::string_view rawSymbol, std::string_view& value) {
    for (const auto& constant : kAppKitStringConstants) {
        if (rawSymbol == constant.symbol) {
            value = constant.value;
            return true;
        }
    }
    return false;
}

bool isAppKitFunction(std::string_view symbol) {
    static constexpr std::string_view kFunctions[] = {
        "NSAccessibilityActionDescription",
        "NSAccessibilityFrameInView",
        "NSAccessibilityPointInView",
        "NSAccessibilityPostNotification",
        "NSAccessibilityPostNotificationWithUserInfo",
        "NSAccessibilityRoleDescription",
        "NSAccessibilityRoleDescriptionForUIElement",
        "NSAccessibilityUnignoredAncestor",
        "NSAccessibilityUnignoredChildren",
        "NSAccessibilityUnignoredDescendant",
        "NSBeep",
        "NSDisableScreenUpdates",
        "NSDrawColorTiledRects",
        "NSDrawNinePartImage",
        "NSDrawThreePartImage",
        "NSEnableScreenUpdates",
        "NSEraseRect",
        "NSFrameRect",
        "NSFrameRectWithWidth",
        "NSFrameRectWithWidthUsingOperation",
        "NSIsControllerMarker",
        "NSRectClip",
        "NSRectFill",
        "NSRectFillList",
        "NSRectFillListUsingOperation",
        "NSRectFillListWithColors",
        "NSRectFillListWithColorsUsingOperation",
        "NSRectFillListWithGrays",
        "NSRunAlertPanel",
        "NSSetFocusRingStyle",
        "NSShowAnimationEffect",
        "NSUpdateDynamicServices",
        "NSAccessibilityEntryPointActionNames",
        "NSAccessibilityEntryPointIsAttributeSettable",
        "NSAccessibilityEntryPointIsAttributeSupported",
        "NSAccessibilityEntryPointPerformAction",
        "NSAccessibilityEntryPointValueForAttribute",
        "NSAccessibilityUnregisterUniqueIdForUIElement",
        "NSSidebarGroupRowFont",
        "NSSidebarGroupRowTextColor_isEmphasized",
        "_NSColorSpaceNameFromNum",
        "_NSNameFromKeyEquivalentString",
        "_NSAccessibilityCustomElementDataProviderSystemTypeFromDataElementSpecifier",
        "_NSApplicationMetricsGatheringEnabled",
    };
    for (const auto candidate : kFunctions) {
        if (symbol == candidate) return true;
    }
    return false;
}

core::Status ensureAppKitClass(std::string_view className,
                               bool metaclass,
                               uint64_t& address) {
    void* cls = objc::nativeClass(className);
    if (cls == nullptr) {
        auto status = objc::ensureWindowsHostClass(
            std::string(className), "NSObject", cls);
        if (!status) return status;
    }
    if (cls == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 did not create AppKit class");
    }
    {
        auto status = win32FoundationPrepareHostClass(className, cls);
        if (!status) return status;
    }
    void* result = metaclass ? objc::nativeMetaClass(className) : cls;
    if (result == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 did not expose AppKit metaclass");
    }
    address = reinterpret_cast<uint64_t>(result);
    return core::Status::ok();
}

}  // namespace

core::Status resolveWin32AppKitCompatProviderSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled) {
    guestAddress = 0;
    handled = true;
    std::string_view stringValue;
    if (appKitStringValue(symbolName, stringValue)) {
        const uint64_t object = win32FoundationStringConstant(stringValue);
        if (object == 0) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "AppKit string constant allocation failed");
        }
        if (!dataSlot(symbolName, object, guestAddress)) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "AppKit data slot allocation failed");
        }
        return core::Status::ok();
    }

    const auto symbol = bareSymbol(symbolName);
    const auto primitiveSlot = [&](uint64_t bits) -> core::Status {
        if (!dataSlot(symbolName, bits, guestAddress)) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "AppKit data slot allocation failed");
        }
        return core::Status::ok();
    };
    if (symbol == "NSAppKitVersionNumber")
        return primitiveSlot(0x40a4fa999999999aULL);
    if (symbol == "NSSliderAccessoryWidthWide")
        return primitiveSlot(0x4052000000000000ULL);  // 72.0
    if (symbol == "NSGridViewSizeForContent")
        return primitiveSlot(0x3810000000000000ULL);  // FLT_MIN as CGFloat
    if (symbol == "NSSplitViewItemUnspecifiedDimension" ||
        symbol == "NSViewNoIntrinsicMetric")
        return primitiveSlot(0xbff0000000000000ULL);  // -1.0
    if (symbol == "_NSTabViewFloatingCell" || symbol == "NSTabViewFloatingCell")
        return primitiveSlot(0);

    if (symbol.starts_with("$s")) {
        if (isSwiftDataSymbol(symbol)) {
            guestAddress = swiftDataSymbol(symbol);
            if (guestAddress == 0) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "AppKit Swift descriptor allocation failed");
            }
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    constexpr std::string_view kClassPrefix = "OBJC_CLASS_$_";
    constexpr std::string_view kMetaClassPrefix = "OBJC_METACLASS_$_";
    if (symbol.starts_with(kClassPrefix) ||
        symbol.starts_with(kMetaClassPrefix)) {
        const bool metaclass = symbol.starts_with(kMetaClassPrefix);
        const auto className = symbol.substr(
            (metaclass ? kMetaClassPrefix : kClassPrefix).size());
        return ensureAppKitClass(className, metaclass, guestAddress);
    }
    if (symbol.starts_with("OBJC_IVAR_$_")) {
        return primitiveSlot(0);
    }

    handled = false;
    return core::Status::ok();
}

core::Status bindWin32AppKitCompatProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    auto status = resolveWin32AppKitCompatProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;

    const auto bare = bareSymbol(symbolName);
    if (bare.starts_with("$s")) {
        handled = true;
        const std::string identity(symbolName);
        return bindWin32ProviderCall("AppKit", symbolName, bridge,
            [identity](auto&) -> core::Status {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "Swift AppKit overlay API is not available on the Win32 host: " +
                        identity);
            }, guestAddress);
    }
    if (!isAppKitFunction(bare)) {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }
    handled = true;
    const std::string symbol(bare);
    return bindWin32ProviderCall("AppKit", symbolName, bridge,
        [symbol](auto& frame) -> core::Status {
            if (symbol == "NSAccessibilityUnignoredDescendant" ||
                symbol == "NSAccessibilityUnignoredAncestor" ||
                symbol == "NSAccessibilityFrameInView" ||
                symbol == "NSAccessibilityPointInView" ||
                symbol == "NSDrawColorTiledRects") {
                // Return the incoming object/rect/point unchanged.
                return core::Status::ok();
            }
            if (symbol == "NSAccessibilityUnignoredChildren") {
                const uint64_t array = win32FoundationEmptyArray();
                if (array == 0) {
                    return core::Status::error(
                        core::StatusCode::ResourceExhausted,
                        "AppKit accessibility array allocation failed");
                }
                frame.generalPurpose[0] = array;
                return core::Status::ok();
            }
            if (symbol == "NSAccessibilityActionDescription" ||
                symbol == "NSAccessibilityRoleDescription" ||
                symbol == "NSAccessibilityRoleDescriptionForUIElement") {
                frame.generalPurpose[0] = win32FoundationStringConstant("");
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
