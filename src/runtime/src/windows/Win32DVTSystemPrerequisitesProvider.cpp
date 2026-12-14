// Mosaic - Win32 DVTSystemPrerequisitesUI facade.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32DVTSystemPrerequisitesProvider.h"

#if defined(_WIN32)

#include <atomic>
#include <string_view>

#include <mosaic/core/Log.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32ProviderBridge.h"

namespace mosaic::runtime::detail {
namespace {

std::string_view bareSymbol(std::string_view symbol) noexcept {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

/// Raw value of DVTFirstLaunchRepairResult that Xcode treats as "continue".
/// Verified from the caller in Xcode's IDEApplication loader:
///
///     bl   _DVTRunModalFirstLaunchRepair
///     cmp  x0, #2
///     b.ne <repair-did-not-complete path>
///
/// The function takes no arguments in that call site (x0 still holds the
/// failed getenv() result when it is reached) and returns the enum in x0.
constexpr uint64_t kFirstLaunchRepairNotRequired = 2;

std::atomic<bool> repairReported{false};

uint32_t hostFirstLaunchRepairResult() noexcept {
    return static_cast<uint32_t>(kFirstLaunchRepairNotRequired);
}

core::Status bindFirstLaunchRepair(exec::AArch64HostCallBridge& bridge,
                                   std::string_view identity,
                                   uint64_t& guestAddress) {
    return bindWin32ProviderCall(
        "DVTSystemPrerequisitesUI", identity, bridge,
        [](exec::AArch64GuestServiceCallFrame& frame) {
            // Fail-closed, but not silent: report the compatibility decision
            // once so a run log shows why the macOS installer UI is absent.
            if (!repairReported.exchange(true, std::memory_order_relaxed)) {
                core::logMessage(
                    core::LogLevel::Info, "prerequisites",
                    "DVTSystemPrerequisitesUI is provided by Mosaic on Windows; "
                    "reporting that no first-launch repair is required");
            }
            frame.generalPurpose[0] = kFirstLaunchRepairNotRequired;
            return core::Status::ok();
        },
        guestAddress);
}

}  // namespace

bool isWin32DVTSystemPrerequisitesInstallName(
    std::string_view installName) noexcept {
    return installName.ends_with(
               "DVTSystemPrerequisitesUI.framework/Versions/A/DVTSystemPrerequisitesUI") ||
           installName == "@mosaic/DVTSystemPrerequisitesUI";
}

core::Status resolveWin32DVTSystemPrerequisitesProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    handled = false;
    if (bareSymbol(symbolName) != "DVTRunModalFirstLaunchRepair") {
        return core::Status::ok();
    }
    guestAddress = reinterpret_cast<uint64_t>(&hostFirstLaunchRepairResult);
    handled = true;
    return core::Status::ok();
}

core::Status bindWin32DVTSystemPrerequisitesProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    handled = false;
    if (bareSymbol(symbolName) != "DVTRunModalFirstLaunchRepair") {
        return core::Status::ok();
    }
    handled = true;
    return bindFirstLaunchRepair(bridge, symbolName, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
