// Mosaic — Win32 translated M8/OpenGL provider.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)
#include <cstddef>
#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec { class AArch64HostCallBridge; }

namespace mosaic::runtime::detail {

struct Win32OpenGLProviderData {
    uint64_t arenaAddress = 0;
    size_t arenaSize = 0;
};

bool isWin32OpenGLInstallName(std::string_view installName);
core::Status bindWin32OpenGLProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);
Win32OpenGLProviderData win32OpenGLProviderData();

}  // namespace mosaic::runtime::detail
#endif
