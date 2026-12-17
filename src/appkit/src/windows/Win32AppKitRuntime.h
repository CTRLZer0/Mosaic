// Mosaic — internal Win32 AppKit Objective-C compatibility bridge.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
struct AArch64GuestServiceCallFrame;
}

namespace mosaic::appkit::detail {

core::Status initializeWin32AppKitRuntime(
    std::map<std::string, uint64_t>& symbols);
core::Status runWin32ApplicationMain(int argc, uint64_t argv, int& exitCode);
using Win32AppKitGuestFunctionInvoker = std::function<core::Status(
    uint64_t function, const std::array<uint64_t, 8>& arguments,
    size_t argumentCount, uint64_t& result)>;
using Win32AppKitGuestFunctionVectorInvoker = std::function<core::Status(
    uint64_t function, const std::array<uint64_t, 8>& arguments,
    size_t argumentCount,
    const std::array<std::array<uint64_t, 2>, 8>& vectorArguments,
    size_t vectorArgumentCount, uint64_t& result)>;
void setWin32AppKitGuestFunctionInvoker(Win32AppKitGuestFunctionInvoker invoker);
void setWin32AppKitGuestFunctionVectorInvoker(
    Win32AppKitGuestFunctionVectorInvoker invoker);
void setWin32AppKitBundlePath(std::string path);
uint64_t win32AppKitApplicationSlot() noexcept;
bool allocateWin32AppKitObject(uint64_t classToken, uint64_t& objectToken);
core::Status dispatchWin32AppKitMessage(
    exec::AArch64GuestServiceCallFrame& frame, bool& handled);
core::Status dispatchWin32AppKitSuperMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t superClassToken,
    bool& handled);

}  // namespace mosaic::appkit::detail
