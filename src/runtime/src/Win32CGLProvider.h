// Mosaic — Win32 translated CGL provider behind M8.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec { class AArch64HostCallBridge; }

namespace mosaic::runtime::detail {

struct Win32CGLProviderData {
    uint64_t address = 0;
    size_t size = 0;
};

core::Status bindWin32CGLProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);
Win32CGLProviderData win32CGLProviderData();

}  // namespace mosaic::runtime::detail
#endif
