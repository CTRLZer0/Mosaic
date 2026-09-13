// Mosaic — Win32 Carbon Text Input Sources provider.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
}

namespace mosaic::runtime::detail {

struct Win32TextInputSourcesRuntimeData {
    uint64_t address = 0;
    size_t size = 0;
};

bool isWin32TextInputSourcesInstallName(std::string_view installName) noexcept;
Win32TextInputSourcesRuntimeData win32TextInputSourcesRuntimeData() noexcept;
core::Status resolveWin32TextInputSourcesProviderSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled);

core::Status bindWin32TextInputSourcesProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
