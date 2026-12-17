// Mosaic ? Win32 CFNetwork compatibility provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CFNetworkProvider.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>
#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"

namespace mosaic::runtime::detail {
namespace {

constexpr std::array<std::pair<std::string_view, std::string_view>, 32> kConstants{{
    {"_kCFHTTPServerRequestHeaderValuesKey", "kCFHTTPServerRequestHeaderValues"},
    {"_kCFHTTPServerRequestHeaders", "kCFHTTPServerRequestHeaders"},
    {"_kCFHTTPServerRequestMethod", "kCFHTTPServerRequestMethod"},
    {"_kCFHTTPServerRequestURL", "kCFHTTPServerRequestURL"},
    {"_kCFHTTPServerSSLSettings", "kCFHTTPServerSSLSettings"},
    {"_kCFHTTPServerServerTrustChain", "kCFHTTPServerServerTrustChain"},
    {"kCFNetworkProxiesExceptionsList", "ExceptionsList"},
    {"kCFNetworkProxiesExcludeSimpleHostnames", "ExcludeSimpleHostnames"},
    {"kCFNetworkProxiesFTPEnable", "FTPEnable"},
    {"kCFNetworkProxiesFTPPort", "FTPPort"},
    {"kCFNetworkProxiesFTPProxy", "FTPProxy"},
    {"kCFNetworkProxiesHTTPEnable", "HTTPEnable"},
    {"kCFNetworkProxiesHTTPPort", "HTTPPort"},
    {"kCFNetworkProxiesHTTPProxy", "HTTPProxy"},
    {"kCFNetworkProxiesHTTPSEnable", "HTTPSEnable"},
    {"kCFNetworkProxiesHTTPSPort", "HTTPSPort"},
    {"kCFNetworkProxiesHTTPSProxy", "HTTPSProxy"},
    {"kCFNetworkProxiesProxyAutoConfigEnable", "ProxyAutoConfigEnable"},
    {"kCFNetworkProxiesProxyAutoConfigURLString", "ProxyAutoConfigURLString"},
    {"kCFNetworkProxiesSOCKSEnable", "SOCKSEnable"},
    {"kCFNetworkProxiesSOCKSPort", "SOCKSPort"},
    {"kCFNetworkProxiesSOCKSProxy", "SOCKSProxy"},
    {"kCFProxyHostNameKey", "kCFProxyHostNameKey"},
    {"kCFProxyPasswordKey", "kCFProxyPasswordKey"},
    {"kCFProxyPortNumberKey", "kCFProxyPortNumberKey"},
    {"kCFProxyTypeFTP", "kCFProxyTypeFTP"},
    {"kCFProxyTypeHTTP", "kCFProxyTypeHTTP"},
    {"kCFProxyTypeHTTPS", "kCFProxyTypeHTTPS"},
    {"kCFProxyTypeKey", "kCFProxyTypeKey"},
    {"kCFProxyTypeNone", "kCFProxyTypeNone"},
    {"kCFProxyTypeSOCKS", "kCFProxyTypeSOCKS"},
    {"kCFProxyUsernameKey", "kCFProxyUsernameKey"},
}};

struct State {
    std::once_flag once;
    std::array<uint64_t, kConstants.size()> slots{};
    bool ready = false;
};
State& state() { static State value; return value; }

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

core::Status ensureState() {
    auto& value = state();
    std::call_once(value.once, [&] {
        value.ready = true;
        for (size_t i = 0; i < kConstants.size(); ++i) {
            value.slots[i] = win32CoreFoundationCreateString(kConstants[i].second, true);
            value.ready = value.ready && value.slots[i] != 0;
        }
    });
    return value.ready ? core::Status::ok()
        : core::Status::error(core::StatusCode::ResourceExhausted,
                              "CFNetwork constant allocation failed");
}

uint64_t constantToken(std::string_view name) {
    for (size_t i = 0; i < kConstants.size(); ++i)
        if (kConstants[i].first == name) return state().slots[i];
    return 0;
}

std::string utf8(const wchar_t* text) {
    if (text == nullptr || *text == L'\0') return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (needed <= 1) return {};
    std::string result(static_cast<size_t>(needed - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, result.data(), needed, nullptr, nullptr);
    return result;
}

std::string trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return std::string(text);
}

struct Endpoint { std::string host; int64_t port = 0; };
Endpoint parseEndpoint(std::string value, int64_t defaultPort) {
    value = trim(value);
    const auto scheme = value.find("://");
    if (scheme != std::string::npos) value.erase(0, scheme + 3);
    Endpoint result{value, defaultPort};
    if (value.empty()) return result;
    const auto colon = value.rfind(':');
    if (colon != std::string::npos && value.find(':') == colon && colon + 1 < value.size()) {
        int64_t parsed = 0;
        const auto* first = value.data() + colon + 1;
        const auto* last = value.data() + value.size();
        auto conversion = std::from_chars(first, last, parsed);
        if (conversion.ec == std::errc{} && conversion.ptr == last && parsed > 0 && parsed <= 65535) {
            result.host = value.substr(0, colon);
            result.port = parsed;
        }
    }
    return result;
}

void addEntry(std::vector<std::pair<uint64_t, uint64_t>>& entries,
              std::string_view key, uint64_t value) {
    const uint64_t keyToken = constantToken(key);
    if (keyToken != 0 && value != 0) entries.emplace_back(keyToken, value);
}
void addString(std::vector<std::pair<uint64_t, uint64_t>>& entries,
               std::string_view key, std::string_view value) {
    if (!value.empty()) addEntry(entries, key, win32CoreFoundationCreateString(value));
}
void addNumber(std::vector<std::pair<uint64_t, uint64_t>>& entries,
               std::string_view key, int64_t value) {
    addEntry(entries, key, win32CoreFoundationCreateNumber(value));
}
void addBoolean(std::vector<std::pair<uint64_t, uint64_t>>& entries,
                std::string_view key, bool value) {
    addEntry(entries, key, win32CoreFoundationCreateBoolean(value));
}

void addProxy(std::vector<std::pair<uint64_t, uint64_t>>& entries,
              std::string_view prefix, std::string_view raw, int64_t defaultPort) {
    const Endpoint endpoint = parseEndpoint(std::string(raw), defaultPort);
    if (endpoint.host.empty()) return;
    addBoolean(entries, std::string(prefix) + "Enable", true);
    addString(entries, std::string(prefix) + "Proxy", endpoint.host);
    addNumber(entries, std::string(prefix) + "Port", endpoint.port);
}

uint64_t copySystemProxySettings() {
    std::vector<std::pair<uint64_t, uint64_t>> entries;
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG config{};
    if (WinHttpGetIEProxyConfigForCurrentUser(&config)) {
        const std::string pac = utf8(config.lpszAutoConfigUrl);
        if (!pac.empty()) {
            addBoolean(entries, "kCFNetworkProxiesProxyAutoConfigEnable", true);
            addString(entries, "kCFNetworkProxiesProxyAutoConfigURLString", pac);
        }
        const std::string proxy = utf8(config.lpszProxy);
        if (!proxy.empty()) {
            bool named = false;
            size_t start = 0;
            while (start <= proxy.size()) {
                const size_t end = proxy.find(';', start);
                const std::string part = trim(std::string_view(proxy).substr(
                    start, end == std::string::npos ? proxy.size() - start : end - start));
                const auto equals = part.find('=');
                if (equals != std::string::npos) {
                    named = true;
                    const std::string kind = part.substr(0, equals);
                    const std::string endpoint = part.substr(equals + 1);
                    if (kind == "http") addProxy(entries, "kCFNetworkProxiesHTTP", endpoint, 80);
                    else if (kind == "https") addProxy(entries, "kCFNetworkProxiesHTTPS", endpoint, 443);
                    else if (kind == "ftp") addProxy(entries, "kCFNetworkProxiesFTP", endpoint, 21);
                    else if (kind == "socks" || kind == "socks5") addProxy(entries, "kCFNetworkProxiesSOCKS", endpoint, 1080);
                }
                if (end == std::string::npos) break;
                start = end + 1;
            }
            if (!named) {
                addProxy(entries, "kCFNetworkProxiesHTTP", proxy, 80);
                addProxy(entries, "kCFNetworkProxiesHTTPS", proxy, 443);
                addProxy(entries, "kCFNetworkProxiesFTP", proxy, 21);
            }
        }
        const std::string bypass = utf8(config.lpszProxyBypass);
        if (!bypass.empty()) {
            std::vector<uint64_t> exceptions;
            bool excludeSimple = false;
            size_t start = 0;
            while (start <= bypass.size()) {
                const size_t end = bypass.find(';', start);
                const std::string item = trim(std::string_view(bypass).substr(
                    start, end == std::string::npos ? bypass.size() - start : end - start));
                if (item == "<local>") excludeSimple = true;
                else if (!item.empty()) exceptions.push_back(win32CoreFoundationCreateString(item));
                if (end == std::string::npos) break;
                start = end + 1;
            }
            if (!exceptions.empty())
                addEntry(entries, "kCFNetworkProxiesExceptionsList",
                         win32CoreFoundationCreateArray(exceptions));
            if (excludeSimple)
                addBoolean(entries, "kCFNetworkProxiesExcludeSimpleHostnames", true);
        }
    }
    if (config.lpszAutoConfigUrl) GlobalFree(config.lpszAutoConfigUrl);
    if (config.lpszProxy) GlobalFree(config.lpszProxy);
    if (config.lpszProxyBypass) GlobalFree(config.lpszProxyBypass);
    return win32CoreFoundationCreateDictionary(entries);
}

core::Status bindFunction(std::string_view symbolName,
                          exec::AArch64HostCallBridge& bridge,
                          uint64_t& guestAddress, bool& handled) {
    const std::string symbol(bareSymbol(symbolName));
    if (symbol.starts_with("OBJC_CLASS_$_") ||
        symbol.starts_with("OBJC_METACLASS_$_")) {
        constexpr std::string_view kClassPrefix = "OBJC_CLASS_$_";
        constexpr std::string_view kMetaClassPrefix = "OBJC_METACLASS_$_";
        const bool metaclass = symbol.starts_with(kMetaClassPrefix);
        const std::string className(symbol.substr(
            (metaclass ? kMetaClassPrefix : kClassPrefix).size()));
        void* cls = nullptr;
        if (void* existing = objc::nativeClass(className); existing != nullptr) {
            cls = existing;
        } else {
            // Compatibility providers may be exercised before AppKit has
            // created the root NSObject class; create it first when absent.
            if (objc::nativeClass("NSObject") == nullptr) {
                void* root = nullptr;
                auto rootStatus = objc::ensureWindowsHostClass(
                    "NSObject", {}, root);
                if (!rootStatus) return rootStatus;
            }
            auto classStatus = objc::ensureWindowsHostClass(
                className, "NSObject", cls);
            if (!classStatus) return classStatus;
            objc::markWindowsHostCompatibilityStubClass(cls);
        }
        if (metaclass) cls = objc::nativeMetaClass(className);
        if (cls == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 did not expose CFNetwork class");
        }
        guestAddress = reinterpret_cast<uint64_t>(cls);
        handled = true;
        return core::Status::ok();
    }
    if (symbol == "CFNetworkCopySystemProxySettings" ||
        symbol == "CFNetworkExecuteProxyAutoConfigurationURL" ||
        symbol == "CFNetworkCopyProxiesForURL" ||
        symbol == "CFHTTPMessageSetHeaderFieldValue" ||
        symbol == "CFHTTPMessageCreateRequest" ||
        symbol == "CFHTTPMessageCopyAllHeaderFields" ||
        symbol == "CFHTTPMessageCopyBody" ||
        symbol == "CFHTTPMessageCopyHeaderFieldValue" ||
        symbol == "CFHTTPMessageCopyRequestURL" ||
        symbol == "CFHTTPMessageCopyResponseStatusLine" ||
        symbol == "CFHTTPMessageGetResponseStatusCode" ||
        symbol == "CFHTTPMessageSetBody" ||
        symbol == "CFReadStreamCreateForHTTPRequest" ||
        symbol == "CFReadStreamCreateWithFTPURL" ||
        symbol == "CFWriteStreamCreateWithFTPURL" ||
        symbol == "NSURLCredentialStorageRemoveSynchronizableCredentials" ||
        symbol.starts_with("_CFHTTPServer") || symbol.starts_with("_CFHost") ||
        symbol.starts_with("_CFNetworkError")) {
        handled = true;
        return bindWin32ProviderCall("CFNetwork", symbolName, bridge,
            [symbol](auto& frame) -> core::Status {
                if (symbol == "CFNetworkCopySystemProxySettings") {
                    frame.generalPurpose[0] = copySystemProxySettings();
                    return frame.generalPurpose[0] != 0
                        ? core::Status::ok()
                        : core::Status::error(core::StatusCode::ResourceExhausted,
                                              "CFNetwork proxy dictionary allocation failed");
                }
                if (symbol == "CFNetworkCopyProxiesForURL") {
                    const std::array<uint64_t, 0> none{};
                    frame.generalPurpose[0] = win32CoreFoundationCreateArray(none);
                    return frame.generalPurpose[0] != 0
                        ? core::Status::ok()
                        : core::Status::error(core::StatusCode::ResourceExhausted,
                                              "CFNetwork proxy array allocation failed");
                }
                if (symbol == "CFHTTPMessageSetHeaderFieldValue" ||
                    symbol == "CFHTTPMessageSetBody" ||
                    symbol == "NSURLCredentialStorageRemoveSynchronizableCredentials") {
                    // No CFHTTPMessage object model or credential storage exists
                    // on this backend; mutation calls are no-ops to preserve the
                    // void contract for callers that already hold a message.
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                if (symbol == "CFHTTPMessageGetResponseStatusCode") {
                    // No valid response object exists; a zero status line is the
                    // documented "no HTTP response" sentinel for CFHTTPMessage.
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                // CFHTTPMessage/CFStream creation and copy calls have no Win32
                // network backend; NULL is the documented failure result and
                // makes callers take their error path. CFHTTPServer is a private
                // CFNetwork SPI with no Win32 listener backend.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

}  // namespace

bool isWin32CFNetworkInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos ? installName : installName.substr(slash + 1);
    return base == "CFNetwork" || base == "CFN";
}

Win32CFNetworkRuntimeData win32CFNetworkRuntimeData() noexcept {
    if (!ensureState()) return {};
    return {reinterpret_cast<uint64_t>(state().slots.data()), sizeof(state().slots)};
}

core::Status resolveWin32CFNetworkProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    auto status = ensureState();
    if (!status) return status;
    const auto symbol = bareSymbol(symbolName);
    for (size_t i = 0; i < kConstants.size(); ++i) {
        if (symbol == kConstants[i].first) {
            guestAddress = reinterpret_cast<uint64_t>(&state().slots[i]);
            handled = true;
            return core::Status::ok();
        }
    }
    guestAddress = 0;
    handled = false;
    return core::Status::ok();
}

core::Status bindWin32CFNetworkProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    auto status = resolveWin32CFNetworkProviderSymbol(symbolName, guestAddress, handled);
    if (!status || handled) return status;
    return bindFunction(symbolName, bridge, guestAddress, handled);
}

}  // namespace mosaic::runtime::detail
#endif
