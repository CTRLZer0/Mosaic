// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
struct AArch64GuestServiceCallFrame;
}

namespace mosaic::runtime::detail {

struct Win32UniformTypeIdentifiersRuntimeData {
    uint64_t address = 0;
    size_t size = 0;
};

bool isWin32UniformTypeIdentifiersInstallName(
    std::string_view installName) noexcept;
Win32UniformTypeIdentifiersRuntimeData
win32UniformTypeIdentifiersRuntimeData() noexcept;
core::Status resolveWin32UniformTypeIdentifiersSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled);
core::Status bindWin32UniformTypeIdentifiersSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);
core::Status dispatchWin32UniformTypeIdentifiersMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
