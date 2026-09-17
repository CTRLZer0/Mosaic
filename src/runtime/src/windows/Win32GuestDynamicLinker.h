// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#if defined(_WIN32)

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Status.h>

#include "Win32LibSystemProvider.h"

namespace mosaic::runtime::detail {

class Win32GuestDynamicLinker {
public:
    static constexpr size_t kErrorSlotSize = 4096;
    static constexpr size_t kMaximumErrorThreads = 256;
    static constexpr size_t kMaximumRemoveImageCallbacks = 4096;

    core::Status configure(Win32GuestDynamicLoader loader);
    core::Status snapshot(Win32GuestDynamicLoader& loader) const;
    core::Status setError(std::string_view message);
    core::Status consumeError(uint64_t& address);
    core::Status registerRemoveImageCallback(uint64_t callback);

    uint64_t errorAddress() noexcept {
        return reinterpret_cast<uint64_t>(errorArena_.data());
    }
    size_t errorSize() const noexcept { return errorArena_.size(); }

private:
    core::Status errorSlotForCurrentThread(size_t& slot);

    mutable std::mutex mutex_;
    Win32GuestDynamicLoader loader_;
    std::array<char, kErrorSlotSize * kMaximumErrorThreads> errorArena_{};
    std::array<bool, kMaximumErrorThreads> errorPending_{};
    std::unordered_map<std::thread::id, size_t> errorSlots_;
    size_t nextErrorSlot_ = 0;
    std::vector<uint64_t> removeImageCallbacks_;
};

}  // namespace mosaic::runtime::detail

#endif
