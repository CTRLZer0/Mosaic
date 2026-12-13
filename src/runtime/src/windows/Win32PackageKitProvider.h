// Mosaic — Win32 PackageKit private-framework compatibility provider.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
struct AArch64GuestServiceCallFrame;
}  // namespace mosaic::exec

namespace mosaic::runtime::detail {

/// PackageKit is a macOS-only installer service. Windows has no package
/// database or installer daemon, so this provider is a conservative fallback:
/// the model classes exist and can be instantiated, preflight succeeds, and
/// every install request stays inert. DVTSystemPrerequisites handles that as
/// "prerequisites unavailable" (see docs/xcode-windows-roadmap.md Phase C).
bool isWin32PackageKitInstallName(std::string_view installName) noexcept;

core::Status resolveWin32PackageKitProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled);

core::Status bindWin32PackageKitProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);

core::Status dispatchWin32PackageKitMessage(
    exec::AArch64GuestServiceCallFrame& frame, bool& handled);

}  // namespace mosaic::runtime::detail

#endif
