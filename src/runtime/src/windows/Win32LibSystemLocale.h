// Mosaic — Darwin locale facade for Win32 translated guests.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstdint>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
}

namespace mosaic::runtime::detail {

class Win32GuestHeap;

class Win32LibSystemLocale {
public:
    core::Status initialize(Win32GuestHeap& heap);
    core::Status bind(std::string_view symbolName,
                      exec::AArch64HostCallBridge& bridge,
                      uint64_t& guestAddress,
                      bool& handled);

private:
    Win32GuestHeap* heap_ = nullptr;
    uint64_t localeToken_ = 0;
    uint64_t localeName_ = 0;
    uint64_t codeset_ = 0;
    uint64_t emptyString_ = 0;
    uint64_t decimalPoint_ = 0;
    uint64_t lconv_ = 0;
};

}  // namespace mosaic::runtime::detail

#endif