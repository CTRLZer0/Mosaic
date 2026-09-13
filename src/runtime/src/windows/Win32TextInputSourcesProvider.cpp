// Mosaic — Win32 Carbon Text Input Sources provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32TextInputSourcesProvider.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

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

constexpr uint32_t kANSIKeyboardLayout = 0x414E5349U;
constexpr std::array<std::pair<std::string_view, std::string_view>, 13> kConstants{{
    {"kTISCategoryKeyboardInputSource", "TISCategoryKeyboardInputSource"},
    {"kTISNotifyEnabledKeyboardInputSourcesChanged",
     "com.apple.Carbon.TISNotifyEnabledKeyboardInputSourcesChanged"},
    {"kTISNotifySelectedKeyboardInputSourceChanged",
     "com.apple.Carbon.TISNotifySelectedKeyboardInputSourceChanged"},
    {"kTISPropertyInputSourceCategory", "TISPropertyInputSourceCategory"},
    {"kTISPropertyInputSourceID", "TISPropertyInputSourceID"},
    {"kTISPropertyInputSourceIsEnabled", "TSMInputSourcePropertyIsEnabled"},
    {"kTISPropertyInputSourceIsInvisible", "TSMInputSourcePropertyIsInvisible"},
    {"kTISPropertyInputSourceLanguages", "TISPropertyInputSourceLanguages"},
    {"kTISPropertyInputSourceType", "TISPropertyInputSourceType"},
    {"kTISPropertyLocalizedName", "TSMInputSourcePropertyLocalizedName"},
    {"kTISPropertyUnicodeKeyLayoutData", "TISPropertyUnicodeKeyLayoutData"},
    {"kTISTypeKeyboardInputMethodModeEnabled", "TISTypeKeyboardInputMethodModeEnabled"},
    {"kTISTypeKeyboardInputMode", "TISTypeKeyboardInputMode"},
}};

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}
std::string utf8(const wchar_t* text) {
    if (text == nullptr || *text == L'\0') return {};
    const int length = WideCharToMultiByte(
        CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (length <= 1) return {};
    std::string result(static_cast<size_t>(length - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1,
                        result.data(), length - 1, nullptr, nullptr);
    return result;
}

struct KeyboardDescription {
    std::string identifier;
    std::string localizedName;
    std::string language;
};

KeyboardDescription currentKeyboardDescription() {
    wchar_t klid[KL_NAMELENGTH]{};
    const bool hasKlid = GetKeyboardLayoutNameW(klid) != FALSE;
    const auto layout = reinterpret_cast<UINT_PTR>(GetKeyboardLayout(0));
    const LANGID languageId = LOWORD(layout);
    wchar_t localeName[LOCALE_NAME_MAX_LENGTH]{};
    const LCID locale = MAKELCID(languageId, SORT_DEFAULT);
    (void)LCIDToLocaleName(locale, localeName, LOCALE_NAME_MAX_LENGTH, 0);

    wchar_t displayName[128]{};
    wchar_t languageName[LOCALE_NAME_MAX_LENGTH]{};
    if (*localeName != L'\0') {
        (void)GetLocaleInfoEx(localeName, LOCALE_SLOCALIZEDDISPLAYNAME,
                              displayName, static_cast<int>(std::size(displayName)));
        (void)GetLocaleInfoEx(localeName, LOCALE_SISO639LANGNAME,
                              languageName, static_cast<int>(std::size(languageName)));
    }

    KeyboardDescription description;
    const std::string id = hasKlid ? utf8(klid) : std::string{};
    description.identifier = "com.microsoft.keylayout." +
        (id.empty() ? std::string("current") : id);
    description.localizedName = utf8(displayName);
    if (description.localizedName.empty()) description.localizedName = "Windows Keyboard";
    description.language = utf8(languageName);
    if (description.language.empty()) description.language = "en";
    return description;
}
struct State {
    std::mutex mutex;
    bool initialized = false;
    std::array<uint64_t, kConstants.size()> constantSlots{};
    uint64_t inputSource = 0;
    uint64_t category = 0;
    uint64_t identifier = 0;
    uint64_t enabled = 0;
    uint64_t invisible = 0;
    uint64_t languages = 0;
    uint64_t type = 0;
    uint64_t localizedName = 0;
};

State& state() {
    static State value;
    return value;
}

core::Status ensureState() {
    auto& value = state();
    std::lock_guard lock(value.mutex);
    if (value.initialized) return core::Status::ok();

    for (size_t index = 0; index < kConstants.size(); ++index) {
        value.constantSlots[index] = win32CoreFoundationCreateString(
            kConstants[index].second, true);
        if (value.constantSlots[index] == 0)
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                      "TIS constant allocation failed");
    }
    const auto keyboard = currentKeyboardDescription();
    value.inputSource = win32CoreFoundationCreateOpaque();
    value.category = win32CoreFoundationCreateString("TISCategoryKeyboardInputSource", true);
    value.identifier = win32CoreFoundationCreateString(keyboard.identifier, true);
    value.enabled = win32CoreFoundationCreateBoolean(true);
    value.invisible = win32CoreFoundationCreateBoolean(false);
    const uint64_t language = win32CoreFoundationCreateString(keyboard.language, true);
    const std::array<uint64_t, 1> languageValues{language};
    value.languages = win32CoreFoundationCreateArray(languageValues);
    value.type = win32CoreFoundationCreateString("TISTypeKeyboardLayout", true);
    value.localizedName = win32CoreFoundationCreateString(keyboard.localizedName, true);
    if (value.inputSource == 0 || value.category == 0 || value.identifier == 0 ||
        value.enabled == 0 || value.invisible == 0 || value.languages == 0 ||
        value.type == 0 || value.localizedName == 0) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "TIS input-source allocation failed");
    }
    value.initialized = true;
    return core::Status::ok();
}

uint64_t propertyValue(std::string_view key) {
    auto& value = state();
    if (key == "TISPropertyInputSourceCategory") return value.category;
    if (key == "TISPropertyInputSourceID") return value.identifier;
    if (key == "TSMInputSourcePropertyIsEnabled") return value.enabled;
    if (key == "TSMInputSourcePropertyIsInvisible") return value.invisible;
    if (key == "TISPropertyInputSourceLanguages") return value.languages;
    if (key == "TISPropertyInputSourceType") return value.type;
    if (key == "TSMInputSourcePropertyLocalizedName") return value.localizedName;
    if (key == "TISPropertyUnicodeKeyLayoutData") return 0;
    return 0;
}
core::Status bindFunction(std::string_view symbolName,
                          exec::AArch64HostCallBridge& bridge,
                          uint64_t& guestAddress,
                          bool& handled) {
    const auto symbol = bareSymbol(symbolName);
    handled = true;
    if (symbol == "TISCopyCurrentKeyboardInputSource") {
        return bindWin32ProviderCall("TextInputSources", symbolName, bridge,
            [](auto& frame) {
                auto status = ensureState();
                if (!status) return status;
                frame.generalPurpose[0] = state().inputSource;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "TISCopyInputMethodKeyboardLayoutOverride") {
        return bindWin32ProviderCall("TextInputSources", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "TISGetInputSourceProperty") {
        return bindWin32ProviderCall("TextInputSources", symbolName, bridge,
            [](auto& frame) {
                auto status = ensureState();
                if (!status) return status;
                if (frame.generalPurpose[0] != state().inputSource) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                std::string key;
                if (!win32CoreFoundationStringValue(
                        frame, frame.generalPurpose[1], key)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = propertyValue(key);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "KBGetLayoutType") {
        return bindWin32ProviderCall("TextInputSources", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = kANSIKeyboardLayout;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "LMGetKbdType") {
        return bindWin32ProviderCall("TextInputSources", symbolName, bridge,
            [](auto& frame) {
                const int subtype = GetKeyboardType(1);
                const int family = GetKeyboardType(0);
                const unsigned value = subtype > 0 ? static_cast<unsigned>(subtype)
                                                   : static_cast<unsigned>(family);
                frame.generalPurpose[0] = value & 0xffU;
                return core::Status::ok();
            }, guestAddress);
    }
    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

}  // namespace
bool isWin32TextInputSourcesInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "Carbon" || base == "HIToolbox" || base == "M2";
}

Win32TextInputSourcesRuntimeData
win32TextInputSourcesRuntimeData() noexcept {
    if (!ensureState()) return {};
    return {reinterpret_cast<uint64_t>(state().constantSlots.data()),
            sizeof(state().constantSlots)};
}

core::Status resolveWin32TextInputSourcesProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    auto status = ensureState();
    if (!status) return status;
    const auto symbol = bareSymbol(symbolName);
    for (size_t index = 0; index < kConstants.size(); ++index) {
        if (symbol == kConstants[index].first) {
            guestAddress = reinterpret_cast<uint64_t>(&state().constantSlots[index]);
            handled = true;
            return core::Status::ok();
        }
    }
    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}
core::Status bindWin32TextInputSourcesProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    auto status = resolveWin32TextInputSourcesProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;
    return bindFunction(symbolName, bridge, guestAddress, handled);
}

}  // namespace mosaic::runtime::detail
#endif
