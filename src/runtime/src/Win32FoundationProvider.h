// Mosaic — Win32 adapter for Dependency Engine Foundation routes.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec { class AArch64HostCallBridge; }

namespace mosaic::runtime::detail {

bool isWin32FoundationInstallName(std::string_view installName) noexcept;

core::Status resolveWin32FoundationProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled);

core::Status bindWin32FoundationProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled);

}  // namespace mosaic::runtime::detail

#endif
