// Mosaic — Win32 Metal/MW provider for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)
#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec { class AArch64HostCallBridge; }
namespace mosaic::runtime::detail {

bool isWin32MetalInstallName(std::string_view installName) noexcept;
core::Status resolveWin32MetalProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled);
core::Status bindWin32MetalProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled);

}  // namespace mosaic::runtime::detail
#endif
