// Mosaic — Foundation object runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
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
void win32FoundationSetApplicationContext(std::string_view bundlePath,
                                          std::string_view executablePath,
                                          std::string_view bundleIdentifier);
using Win32FoundationGuestCallback = std::function<core::Status(
    uint64_t function, const std::array<uint64_t, 8>& arguments,
    size_t argumentCount, uint64_t& result)>;
void win32FoundationSetGuestFunctionCallback(
    Win32FoundationGuestCallback callback);
core::Status win32FoundationInvokeGuestFunction(
    uint64_t function, const std::array<uint64_t, 8>& arguments,
    size_t argumentCount, uint64_t& result);
core::Status win32FoundationInvokeGuestBlock(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t block,
    const std::array<uint64_t, 8>& userArguments, size_t userArgumentCount,
    uint64_t& result);
uint64_t win32FoundationStringConstant(std::string_view text);
bool win32FoundationErrorInfo(uint64_t token, std::string& domain,
                              int64_t& code, uint64_t& userInfo);
uint64_t win32FoundationExceptionTypeSlot(std::string_view className);
uint64_t win32FoundationEmptyArray();
uint64_t win32FoundationEmptyDictionary();
uint64_t win32FoundationCreateNumberObject(std::string_view text);
enum class Win32FoundationObjectCategory {
    None,
    String,
    Array,
    Dictionary,
    Other,
};
Win32FoundationObjectCategory win32FoundationObjectCategory(
    uint64_t objectToken) noexcept;
size_t win32FoundationArrayCount(uint64_t objectToken) noexcept;
bool win32FoundationArrayValue(uint64_t objectToken, size_t index,
                               uint64_t& out) noexcept;
bool win32FoundationDictionaryTextValue(uint64_t objectToken,
                                        std::string_view key,
                                        uint64_t& out) noexcept;
bool win32FoundationStringValue(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t objectToken, std::string& out);

bool allocateWin32FoundationObject(uint64_t classToken,
                                   uint64_t& objectToken);

core::Status dispatchWin32FoundationMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    bool& handled);
core::Status dispatchWin32FoundationSuperMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    uint64_t superClassToken, bool& handled);

/// Resolves a Foundation data export such as an NSString constant or the
/// NSFoundationVersionNumber scalar to the guest-visible address of a stable
/// host slot. Returns false when the symbol is not a Foundation data symbol,
/// so the caller can fall through to the CoreFoundation resolver.
bool win32FoundationDataSymbol(std::string_view symbolName,
                               uint64_t& guestAddress);
core::Status win32FoundationPrepareHostClass(std::string_view className,
                                             void* hostClass);

core::Status bindWin32FoundationFunction(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
