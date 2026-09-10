// Mosaic — shared translated-call binding for Win32 providers.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <string>
#include <string_view>
#include <utility>

#include <mosaic/core/Status.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/DarwinBridgeABI.h>

namespace mosaic::runtime::detail {

inline core::Status bindWin32ProviderCall(
    std::string_view provider, std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    exec::AArch64TypedHostCallHandler handler,
    uint64_t& guestAddress, bool tailCall = false) {
    const auto abi = exec::darwinBridgeABIForSymbol(symbolName);
    if (abi.callingConvention ==
        exec::TranslatedBridgeCallingConvention::Unspecified) {
        return core::Status::error(core::StatusCode::Unsupported,
            std::string(provider) + " symbol has no translated ABI: " +
                std::string(symbolName));
    }
    return tailCall
        ? bridge.bindTailCall(symbolName, abi, std::move(handler), guestAddress)
        : bridge.bind(symbolName, abi, std::move(handler), guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
