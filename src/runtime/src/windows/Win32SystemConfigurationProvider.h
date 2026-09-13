// Mosaic — Win32 SystemConfiguration adapter for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#if defined(_WIN32)
#include <cstdint>
#include <string_view>
#include <mosaic/core/Status.h>
namespace mosaic::exec { class AArch64HostCallBridge; }
namespace mosaic::runtime::detail {
bool isWin32SystemConfigurationInstallName(std::string_view installName) noexcept;
core::Status bindWin32SystemConfigurationProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled);
}  // namespace mosaic::runtime::detail
#endif
