// Mosaic — Win32 CoreText/MX provider for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec { class AArch64HostCallBridge; }
namespace mosaic::runtime::detail {

struct Win32CoreTextRuntimeData {
    uint64_t address = 0;
    size_t size = 0;
};

bool isWin32CoreTextInstallName(std::string_view installName) noexcept;
Win32CoreTextRuntimeData win32CoreTextRuntimeData() noexcept;
core::Status resolveWin32CoreTextProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled);
core::Status bindWin32CoreTextProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled);

}  // namespace mosaic::runtime::detail
#endif
