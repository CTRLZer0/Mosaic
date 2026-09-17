// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32GuestReturnArena.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <stdexcept>
#include <system_error>

namespace mosaic::runtime::detail {
namespace {

core::Status lockFailure(std::string_view operation) {
    return core::Status::error(core::StatusCode::InternalError,
                               "guest return arena " + std::string(operation) +
                                   " lock failed");
}

}  // namespace

Win32GuestReturnArena::Win32GuestReturnArena() : arena_(kCapacity, '\0') {}

core::Status Win32GuestReturnArena::store(std::string_view value, uint64_t& address) {
    address = 0;
    if (value.size() >= arena_.size()) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest return string exceeds arena capacity");
    }
    try {
        std::lock_guard lock(mutex_);
        const auto found = offsets_.find(value);
        if (found != offsets_.end()) {
            address = reinterpret_cast<uint64_t>(arena_.data() + found->second);
            return core::Status::ok();
        }

        const size_t required = value.size() + 1U;
        if (required > arena_.size() - offset_) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "guest return arena is full");
        }
        const size_t assigned = offset_;
        offsets_.emplace(std::string(value), assigned);
        if (!value.empty()) {
            std::memcpy(arena_.data() + assigned, value.data(), value.size());
        }
        arena_[assigned + value.size()] = '\0';
        offset_ += required;
        address = reinterpret_cast<uint64_t>(arena_.data() + assigned);
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest return arena exhausted host memory");
    } catch (const std::length_error&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "guest return arena exceeds host container limits");
    } catch (const std::system_error&) {
        return lockFailure("store");
    }
}

core::Status Win32GuestReturnArena::reset() {
    try {
        std::lock_guard lock(mutex_);
        if (offset_ != 0) {
            std::fill(arena_.begin(), arena_.begin() + static_cast<std::ptrdiff_t>(offset_), '\0');
        }
        offsets_.clear();
        offset_ = 0;
        return core::Status::ok();
    } catch (const std::system_error&) {
        return lockFailure("reset");
    }
}

}  // namespace mosaic::runtime::detail
