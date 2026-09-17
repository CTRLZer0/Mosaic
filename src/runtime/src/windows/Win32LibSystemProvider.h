// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
struct AArch64GuestServiceCallFrame;
}

namespace mosaic::runtime::detail {

struct Win32LibSystemProviderState;

struct Win32LibSystemProviderData {
    uint64_t stackGuardAddress = 0;
    uint64_t stdinPointerAddress = 0;
    uint64_t stdoutPointerAddress = 0;
    uint64_t stderrPointerAddress = 0;
    uint64_t returnArenaAddress = 0;
    size_t returnArenaSize = 0;
    uint64_t loaderErrorAddress = 0;
    size_t loaderErrorSize = 0;
    uint64_t heapAddress = 0;
    size_t heapSize = 0;
    uint64_t runeLocaleAddress = 0;
    size_t runeLocaleSize = 0;
    uint64_t timezoneDataAddress = 0;
    size_t timezoneDataSize = 0;
    uint64_t mbCurMaxAddress = 0;
    size_t mbCurMaxSize = 0;
    uint64_t machTaskSelfAddress = 0;
    size_t machTaskSelfSize = 0;
    uint64_t dispatchMainQueueAddress = 0;
    size_t dispatchMainQueueSize = 0;
    uint64_t resolverStateAddress = 0;
    size_t resolverStateSize = 0;
};
struct Win32GuestUnwindSections {
    uint64_t machHeader = 0;
    uint64_t dwarfSection = 0;
    uint64_t dwarfSectionLength = 0;
    uint64_t compactUnwindSection = 0;
    uint64_t compactUnwindSectionLength = 0;
};

struct Win32GuestAddressInfo {
    std::string imagePath;
    uint64_t imageBase = 0;
    std::string symbolName;
    uint64_t symbolAddress = 0;
};

struct Win32GuestDynamicLoader {
    std::function<core::Status(exec::AArch64GuestServiceCallFrame& frame,
                               uint64_t callerAddress,
                               std::string_view path,
                               uint64_t mode,
                               uint64_t& handle)> open;
    std::function<core::Status(exec::AArch64GuestServiceCallFrame& frame,
                               uint64_t handle, std::string_view symbol,
                               uint64_t& address)> symbol;
    std::function<core::Status(uint64_t handle)> close;
    std::function<core::Status(exec::AArch64GuestServiceCallFrame& frame,
                               uint64_t callerAddress, std::string_view path,
                               uint64_t& entryPoint)> execute;
    std::function<bool(uint64_t address, Win32GuestUnwindSections& out)> unwindSections;
    std::function<bool(uint64_t address, Win32GuestAddressInfo& out)> addressInfo;
    std::function<core::Status(uint64_t function, uint64_t argument, uint64_t dso)> atExit;
    std::function<core::Status(uint64_t function, uint64_t argument, size_t stackSize, uint64_t& result)> invokeGuest;
};

std::shared_ptr<Win32LibSystemProviderState>
makeWin32LibSystemProviderState();

Win32LibSystemProviderData win32LibSystemProviderData(
    const std::shared_ptr<Win32LibSystemProviderState>& state) noexcept;

core::Status configureWin32LibSystemDynamicLoader(
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    Win32GuestDynamicLoader loader);

bool isWin32LibSystemInstallName(std::string_view installName) noexcept;

core::Status bindWin32LibSystemLazyTrap(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress);

core::Status bindWin32LibSystemProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
