// Mosaic — Win32 CoreServices/Carbon compatibility provider.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
}

namespace mosaic::runtime::detail {

bool isWin32CoreServicesInstallName(std::string_view installName) noexcept;

core::Status bindWin32CoreServicesProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);

// Data exports (Spotlight attribute-name constants) have no typed call bridge;
// they resolve to a stable pointer slot and are reachable without a translated
// bridge, like Foundation's data resolver.
core::Status resolveWin32CoreServicesDataSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
