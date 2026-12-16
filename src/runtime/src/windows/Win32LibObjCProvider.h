// Mosaic — Win32 adapter for Dependency Engine native libobjc routes.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::appkit { class AppKitCompat; }
namespace mosaic::exec { class AArch64HostCallBridge; }

namespace mosaic::runtime::detail {

struct Win32LibSystemProviderState;

struct Win32LibObjCProviderData {
    uint64_t address = 0;
    size_t size = 0;
};

Win32LibObjCProviderData win32LibObjCProviderData() noexcept;
bool isWin32LibObjCInstallName(std::string_view installName) noexcept;
core::Status bindWin32LibObjCProviderCall(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    const appkit::AppKitCompat& appKit,
    uint64_t& guestAddress,
    bool& handled,
    const std::shared_ptr<Win32LibSystemProviderState>& systemState = nullptr);

}  // namespace mosaic::runtime::detail

#endif
