// Mosaic — Win32 CUPS/PPD compatibility provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CUPSProvider.h"

#if defined(_WIN32)

#include <string>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/TranslatedBridgeABI.h>

namespace mosaic::runtime::detail {
namespace {

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

exec::TranslatedBridgeABI cupsTrapABI() {
    exec::TranslatedBridgeABI abi;
    abi.callingConvention = exec::TranslatedBridgeCallingConvention::DarwinC;
    abi.result = exec::TranslatedBridgeValueClass::GPR;
    abi.argumentCount = 8;
    for (size_t index = 0; index < abi.argumentCount; ++index)
        abi.arguments[index] = exec::TranslatedBridgeValueClass::GPR;
    return abi;
}

}  // namespace

bool isWin32CUPSInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "ME" || base == "libcups" ||
           base == "libcups.2.dylib";
}

core::Status bindWin32CUPSProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    const auto symbol = bareSymbol(symbolName);
    handled = symbol.starts_with("ppd") || symbol.starts_with("cups");
    if (!handled) return core::Status::ok();

    const std::string identity(symbolName);
    return bridge.bind(identity, cupsTrapABI(),
        [identity](auto&) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "CUPS API is not available on the Win32 host: " + identity);
        }, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
