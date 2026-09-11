// Mosaic — Darwin C-string facade for Win32 translated guests.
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
class Win32GuestHeap;

core::Status bindWin32LibSystemString(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    Win32GuestHeap& heap,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
