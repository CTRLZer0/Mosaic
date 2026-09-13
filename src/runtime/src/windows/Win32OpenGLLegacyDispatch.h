// Mosaic — typed Win32 dispatch for the desktop OpenGL 1.x M8 surface.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)
#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec { class AArch64HostCallBridge; }

namespace mosaic::runtime::detail {

core::Status bindWin32OpenGLLegacySymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail
#endif
