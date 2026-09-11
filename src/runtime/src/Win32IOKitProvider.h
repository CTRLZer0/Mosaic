// Mosaic — Win32 IOKit compatibility for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#if defined(_WIN32)
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <mosaic/core/Status.h>
namespace mosaic::exec { class AArch64HostCallBridge; }
namespace mosaic::runtime::detail {
struct Win32IOKitProviderData {
    uint64_t address = 0;
    size_t size = 0;
};
bool isWin32IOKitInstallName(std::string_view installName) noexcept;
Win32IOKitProviderData win32IOKitProviderData() noexcept;
core::Status bindWin32IOKitProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);
}  // namespace mosaic::runtime::detail
#endif