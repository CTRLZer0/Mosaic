// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/process/CommandLimits.h>

namespace mosaic::runtime::detail {

class Win32GuestReturnArena {
public:
    static constexpr size_t kCapacity =
        MOSAIC_COMMAND_MAX_TEXT_BYTES + MOSAIC_COMMAND_MAX_ENTRY_BYTES;

    Win32GuestReturnArena();

    core::Status store(std::string_view value, uint64_t& address);
    core::Status reset();

    uint64_t address() noexcept { return reinterpret_cast<uint64_t>(arena_.data()); }
    size_t size() const noexcept { return arena_.size(); }

private:
    mutable std::mutex mutex_;
    std::vector<char> arena_;
    std::map<std::string, size_t, std::less<>> offsets_;
    size_t offset_ = 0;
};

}  // namespace mosaic::runtime::detail
