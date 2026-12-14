// Mosaic — Win32 libc/pthread primitives for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::exec {
class AArch64HostCallBridge;
struct AArch64GuestServiceCallFrame;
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

    core::Status cloneCStringVector(
        const exec::AArch64GuestServiceCallFrame& frame, uint64_t sourceArray,
        std::string_view fallbackFirst, uint64_t& clonedArray, size_t& count,
        std::vector<std::string>* clonedEntries = nullptr);

    uint64_t heapAddress() const noexcept;
    size_t heapSize() const noexcept;
    uint64_t allocateGuestMemory(size_t size,
                                 size_t alignment = alignof(std::max_align_t));
    uint64_t reallocateGuestMemory(uint64_t address, size_t size);
    bool releaseGuestMemory(uint64_t address);
    uint64_t currentThreadToken();
    uint64_t allocateThreadToken();
    void adoptCurrentThreadToken(uint64_t token);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mosaic::runtime::detail

#endif
