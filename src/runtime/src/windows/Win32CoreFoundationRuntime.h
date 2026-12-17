// Mosaic — CoreFoundation C runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
struct AArch64GuestServiceCallFrame;
}

namespace mosaic::runtime::detail {

struct Win32CoreFoundationRuntimeData {
    uint64_t arenaAddress = 0;
    size_t arenaSize = 0;
};

Win32CoreFoundationRuntimeData win32CoreFoundationRuntimeData() noexcept;
core::Status win32CoreFoundationSetApplicationContext(
    std::string_view bundlePath, std::string_view executablePath,
    std::string_view bundleIdentifier);
uint64_t win32CoreFoundationCreateString(std::string_view text, bool immortal = true);
uint64_t win32CoreFoundationCreateArray(std::span<const uint64_t> values);
uint64_t win32CoreFoundationCreateBoolean(bool value);
uint64_t win32CoreFoundationCreateNumber(int64_t value);
uint64_t win32CoreFoundationCreateDictionary(
    std::span<const std::pair<uint64_t, uint64_t>> entries);
uint64_t win32CoreFoundationCreateURL(std::string_view path, bool immortal = true);
uint64_t win32CoreFoundationCreateOpaque();
uint64_t win32CoreFoundationRunLoopToken();
bool win32CoreFoundationStringValue(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, std::string& out);
bool win32CoreFoundationURLValue(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t address, std::string& out);
bool win32CoreFoundationCFStringValue(uint64_t address, std::string& out);
bool win32CoreFoundationArrayValues(uint64_t address,
                                    std::vector<uint64_t>& out);
bool win32CoreFoundationSetValues(uint64_t address,
                                  std::vector<uint64_t>& out);
bool win32CoreFoundationDictionaryEntries(
    uint64_t address, std::vector<std::pair<uint64_t, uint64_t>>& out);
bool win32CoreFoundationDataValue(uint64_t address, std::string& out);
core::Status resolveWin32CoreFoundationDataSymbol(
    std::string_view symbolName,
    uint64_t& guestAddress,
    bool& handled);

core::Status bindWin32CoreFoundationSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled);

}  // namespace mosaic::runtime::detail

#endif
