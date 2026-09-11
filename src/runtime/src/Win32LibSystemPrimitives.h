// Mosaic — Win32 libc/pthread primitives for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
}

namespace mosaic::runtime::detail {

class Win32LibSystemPrimitives {
public:
    Win32LibSystemPrimitives();
    ~Win32LibSystemPrimitives();
    Win32LibSystemPrimitives(const Win32LibSystemPrimitives&) = delete;
    Win32LibSystemPrimitives& operator=(const Win32LibSystemPrimitives&) = delete;

    core::Status initialize();
    core::Status bind(std::string_view symbolName,
                      exec::AArch64HostCallBridge& bridge,
                      uint64_t& guestAddress,
                      bool& handled);

    uint64_t heapAddress() const noexcept;
    size_t heapSize() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mosaic::runtime::detail

#endif
