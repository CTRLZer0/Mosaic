// Mosaic - Win32 DVTSystemPrerequisitesUI facade.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
}  // namespace mosaic::exec

namespace mosaic::runtime::detail {

/// DVTSystemPrerequisitesUI is macOS's component-installer UI. It is a
/// private SwiftUI application layer: Windows has neither the component
/// database nor a SwiftUI implementation, so loading the framework would only
/// pull in hundreds of SwiftUI symbols that cannot execute here.
///
/// Mosaic therefore routes the framework to this provider instead of mapping
/// it. The only entry point the audited closure imports from it is
/// DVTRunModalFirstLaunchRepair, whose contract is verified from the caller:
/// Xcode compares the result with 2 and continues only when it is 2, i.e.
/// "no repair required". Windows prerequisites are owned by Mosaic, so that is
/// the truthful answer; the framework's UI is never presented.
bool isWin32DVTSystemPrerequisitesInstallName(
    std::string_view installName) noexcept;

/// Host-address form used by non-translated preparation paths.
core::Status resolveWin32DVTSystemPrerequisitesProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled);

/// Translated-bridge form used by ARM64 guests on x86-64 Windows.
core::Status bindWin32DVTSystemPrerequisitesProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
