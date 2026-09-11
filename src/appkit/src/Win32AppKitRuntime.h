// Mosaic — internal Win32 AppKit Objective-C compatibility bridge.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstdint>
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
uint64_t win32AppKitApplicationSlot() noexcept;
bool allocateWin32AppKitObject(uint64_t classToken, uint64_t& objectToken);
core::Status dispatchWin32AppKitMessage(
    exec::AArch64GuestServiceCallFrame& frame, bool& handled);

}  // namespace mosaic::appkit::detail
