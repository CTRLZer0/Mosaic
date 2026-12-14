// Mosaic - Win32 libc++ runtime surface for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstdint>
#include <memory>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
}  // namespace mosaic::exec

namespace mosaic::runtime::detail {

struct Win32LibSystemProviderState;

/// libc++ is not present as a Darwin guest image on Windows, and the macOS
/// SDK headers shipped with this Xcode fixture are scrubbed, so the runtime
/// surface imported by the Swift runtime is provided as typed host code.
///
/// The implementations follow libc++'s documented ABI: the 24-byte
/// `std::__1::basic_string` representation (long: {cap<<1|1, size, data};
/// short: {size<<1, data[23]}), Itanium mangled entry points and the standard
/// hidden return pointer (x8) for by-value `std::string` returns. String
/// storage comes from the same guest heap malloc/free use, so guest code and
/// Mosaic providers observe one allocator.
bool isWin32LibCxxInstallName(std::string_view installName) noexcept;

core::Status bindWin32LibCxxProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    const std::shared_ptr<Win32LibSystemProviderState>& state,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
