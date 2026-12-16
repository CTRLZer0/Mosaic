// Mosaic - Win32 SwiftUI compatibility symbol provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32SwiftUICompatProvider.h"

#if defined(_WIN32)

#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32ProviderBridge.h"

namespace mosaic::runtime::detail {
namespace {

struct SwiftUICompatState {
    std::mutex mutex;
    std::unordered_map<std::string, uint64_t> dataSymbols;
};

SwiftUICompatState& swiftUICompatState() {
    static auto* value = new SwiftUICompatState;
    return *value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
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
    auto& state = swiftUICompatState();
    std::lock_guard lock(state.mutex);
    const std::string key(symbol);
    if (const auto found = state.dataSymbols.find(key);
        found != state.dataSymbols.end()) {
        return found->second;
    }
    constexpr size_t kDescriptorSize = 128;
    auto* block = new (std::nothrow) uint8_t[kDescriptorSize]();
    if (block == nullptr) return 0;
    const uint64_t address = reinterpret_cast<uint64_t>(block);
    state.dataSymbols.emplace(key, address);
    return address;
}

}  // namespace

bool isWin32SwiftUICompatInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "MSUI" || base == "SwiftUI" ||
           base == "DeveloperToolsSupport" || base == "Feedback" ||
           base == "TipKit" || base == "CoreTransferable" ||
           base == "DVTSystemPrerequisitesUI";
}

bool isWin32SwiftOverlayGuestImage(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base.starts_with("libswift") && base.ends_with(".dylib");
}

core::Status bindWin32SwiftOverlayFallbackSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    guestAddress = 0;
    handled = true;
    const auto symbol = bareSymbol(symbolName);
    if (isSwiftDataSymbol(symbol)) {
        guestAddress = swiftDataSymbol(symbol);
        if (guestAddress == 0) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "Swift overlay descriptor allocation failed");
        }
        return core::Status::ok();
    }
    const std::string identity(symbolName);
    return bindWin32ProviderCall("SwiftOverlay", symbolName, bridge,
        [identity, symbol](auto&) -> core::Status {
            if (isSwiftDataSymbol(symbol)) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "Swift overlay metadata is unavailable on the Win32 host: " +
                        identity);
            }
            return core::Status::error(
                core::StatusCode::Unsupported,
                "Swift overlay API is not available on the Win32 host: " +
                    identity);
        }, guestAddress);
}

core::Status bindWin32SwiftUICompatProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    guestAddress = 0;
    handled = true;
    const auto symbol = bareSymbol(symbolName);
    if (symbol.starts_with("OBJC_CLASS_$_") ||
        symbol.starts_with("OBJC_METACLASS_$_")) {
        const bool metaclass = symbol.starts_with("OBJC_METACLASS_$_");
        constexpr std::string_view kClassPrefix = "OBJC_CLASS_$_";
        constexpr std::string_view kMetaClassPrefix = "OBJC_METACLASS_$_";
        const auto className = symbol.substr(
            (metaclass ? kMetaClassPrefix : kClassPrefix).size());
        void* cls = objc::nativeClass(className);
        if (cls == nullptr) {
            auto status = objc::ensureWindowsHostClass(
                std::string(className), "NSObject", cls);
            if (!status) return status;
        }
        void* result = metaclass ? objc::nativeMetaClass(className) : cls;
        if (result == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 did not expose SwiftUI class");
        }
        guestAddress = reinterpret_cast<uint64_t>(result);
        return core::Status::ok();
    }
    if (isSwiftDataSymbol(symbol)) {
        guestAddress = swiftDataSymbol(symbol);
        if (guestAddress == 0) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "SwiftUI descriptor allocation failed");
        }
        return core::Status::ok();
    }
    const std::string identity(symbolName);
    return bindWin32ProviderCall("SwiftUI", symbolName, bridge,
        [identity](auto&) -> core::Status {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "SwiftUI API is not available on the Win32 host: " + identity);
        }, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
