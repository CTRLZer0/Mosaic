// Mosaic — CoreFoundation C runtime for translated Darwin guests on Win32.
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

struct Win32CoreFoundationRuntimeData {
    uint64_t arenaAddress = 0;
    size_t arenaSize = 0;
};

Win32CoreFoundationRuntimeData win32CoreFoundationRuntimeData() noexcept;
core::Status resolveWin32CoreFoundationDataSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled);

core::Status bindWin32CoreFoundationSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
