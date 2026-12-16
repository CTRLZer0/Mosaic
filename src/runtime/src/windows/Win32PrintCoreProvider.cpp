// Mosaic — Win32 PrintCore/ApplicationServices compatibility provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32PrintCoreProvider.h"

#if defined(_WIN32)

#include <string>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/TranslatedBridgeABI.h>

#include "Win32ProviderBridge.h"

namespace mosaic::runtime::detail {
namespace {

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

exec::TranslatedBridgeABI printCoreTrapABI() {
    exec::TranslatedBridgeABI abi;
    abi.callingConvention = exec::TranslatedBridgeCallingConvention::DarwinC;
    abi.result = exec::TranslatedBridgeValueClass::GPR;
    abi.argumentCount = 8;
    for (size_t index = 0; index < abi.argumentCount; ++index)
        abi.arguments[index] = exec::TranslatedBridgeValueClass::GPR;
    return abi;
}

}  // namespace

bool isWin32PrintCoreInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "M1" || base == "PrintCore" ||
           base == "ApplicationServices";
}

core::Status bindWin32PrintCoreProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    const auto symbol = bareSymbol(symbolName);
    if (symbol == "UAZoomEnabled" || symbol == "UAZoomChangeFocus" ||
        symbol == "_AXGetClientForCurrentRequestUntrusted" ||
        symbol == "CoreDragChangeBehaviors" ||
        symbol == "CoreDragGetCurrentDrag") {
        handled = true;
        const std::string owned(symbol);
        return bindWin32ProviderCall("PrintCore", symbolName, bridge,
            [owned](auto& frame) -> core::Status {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    handled = symbol.starts_with("PM");
    if (!handled) return core::Status::ok();

    const std::string identity(symbolName);
    return bridge.bind(identity, printCoreTrapABI(),
        [identity](auto&) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "PrintCore API is not available on the Win32 host: " + identity);
        }, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
