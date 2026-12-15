// Mosaic — Foundation object runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
struct AArch64GuestServiceCallFrame;
}

namespace mosaic::runtime::detail {

struct Win32FoundationRuntimeData {
    uint64_t stringArenaAddress = 0;
    size_t stringArenaSize = 0;
    uint64_t dataArenaAddress = 0;
    size_t dataArenaSize = 0;
};
Win32FoundationRuntimeData win32FoundationRuntimeData() noexcept;
void win32FoundationSetProcessName(std::string_view processName);
uint64_t win32FoundationStringConstant(std::string_view text);
uint64_t win32FoundationExceptionTypeSlot(std::string_view className);
uint64_t win32FoundationEmptyArray();
uint64_t win32FoundationEmptyDictionary();
bool win32FoundationStringValue(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t objectToken, std::string& out);

bool allocateWin32FoundationObject(uint64_t classToken,
                                   uint64_t& objectToken);

core::Status dispatchWin32FoundationMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    bool& handled);

/// Resolves a Foundation data export such as an NSString constant or the
/// NSFoundationVersionNumber scalar to the guest-visible address of a stable
/// host slot. Returns false when the symbol is not a Foundation data symbol,
/// so the caller can fall through to the CoreFoundation resolver.
bool win32FoundationDataSymbol(std::string_view symbolName,
                               uint64_t& guestAddress);

core::Status bindWin32FoundationFunction(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
