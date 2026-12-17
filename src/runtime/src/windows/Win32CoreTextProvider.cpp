// Mosaic — Win32 CoreText/MX provider for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CoreTextProvider.h"

#if defined(_WIN32)
#include <array>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"

namespace mosaic::runtime::detail {
namespace {

constexpr std::array<std::pair<std::string_view, std::string_view>, 16> kConstants{{
    {"kCTFontCopyrightNameKey", "CTFontCopyrightName"},
    {"kCTFontDescriptorTextStyleAttribute", "NSCTFontUIUsageAttribute"},
    {"kCTFontDescriptorTextStyleRegular", "CTFontRegularUsage"},
    {"kCTFontAttributeName", "NSFont"},
    {"kCTRunDelegateAttributeName", "CTRunDelegate"},
    {"kCTFontFamilyNameAttribute", "NSFontFamilyAttribute"},
    {"kCTFontLanguagesAttribute", "NSCTFontLanguagesAttribute"},
    {"kCTFontSizeAttribute", "NSFontSizeAttribute"},
    {"kCTFontSlantTrait", "NSCTFontSlantTrait"},
    {"kCTFontStyleNameAttribute", "NSFontFaceAttribute"},
    {"kCTFontSymbolicTrait", "NSCTFontSymbolicTrait"},
    {"kCTFontTraitsAttribute", "NSCTFontTraitsAttribute"},
    {"kCTFontURLAttribute", "NSCTFontFileURLAttribute"},
    {"kCTFontUniqueNameKey", "CTFontUniqueName"},
    {"kCTFontVariationAttribute", "NSCTFontVariationAttribute"},
    {"kCTFontWeightTrait", "NSCTFontWeightTrait"},
}};

struct State {
    std::once_flag once;
    std::array<uint64_t, kConstants.size()> slots{};
    bool ready = false;
};

State& state() {
    static State value;
    return value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}
core::Status ensureState() {
    auto& value = state();
    std::call_once(value.once, [&] {
        value.ready = true;
        for (size_t index = 0; index < kConstants.size(); ++index) {
            value.slots[index] = win32CoreFoundationCreateString(
                kConstants[index].second, true);
            value.ready = value.ready && value.slots[index] != 0;
        }
    });
    return value.ready ? core::Status::ok() :
        core::Status::error(core::StatusCode::ResourceExhausted,
                            "CoreText data-symbol allocation failed");
}

core::Status unsupportedCoreText(std::string_view symbol) {
    return core::Status::error(
        core::StatusCode::Unsupported,
        "Win32 CoreText semantic backend is not implemented for " +
            std::string(symbol));
}

}  // namespace

bool isWin32CoreTextInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "CoreText" || base == "MX";
}
Win32CoreTextRuntimeData win32CoreTextRuntimeData() noexcept {
    if (!ensureState()) return {};
    return {reinterpret_cast<uint64_t>(state().slots.data()),
            state().slots.size() * sizeof(uint64_t)};
}

core::Status resolveWin32CoreTextProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    guestAddress = 0;
    handled = true;
    auto status = ensureState();
    if (!status) return status;
    const auto symbol = bareSymbol(symbolName);
    for (size_t index = 0; index < kConstants.size(); ++index) {
        if (symbol == kConstants[index].first) {
            guestAddress = reinterpret_cast<uint64_t>(&state().slots[index]);
            return core::Status::ok();
        }
    }
    handled = false;
    return core::Status::ok();
}
core::Status bindWin32CoreTextProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    auto status = resolveWin32CoreTextProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;

    const std::string symbol(bareSymbol(symbolName));
    if (!std::string_view(symbol).starts_with("CT")) {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }
    handled = true;
    if (symbol == "CTFontManagerRegisterFontsForURL" ||
        symbol == "CTFontManagerRegisterFontsForURLs" ||
        symbol == "CTFontManagerRegisterGraphicsFont" ||
        symbol == "CTFontManagerUnregisterFontsForURL" ||
        symbol == "CTFontManagerUnregisterFontsForURLs" ||
        symbol == "CTFontManagerUnregisterGraphicsFont") {
        return bindWin32ProviderCall("CoreText", symbolName, bridge,
            [](auto& frame) {
                // UI font registration is a no-op on Win32; report success
                // so startup continues to the menu/welcome window path.
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }, guestAddress);
    }
    return bindWin32ProviderCall("CoreText", symbolName, bridge,
        [symbol](auto&) { return unsupportedCoreText(symbol); }, guestAddress);
}

}  // namespace mosaic::runtime::detail
#endif
