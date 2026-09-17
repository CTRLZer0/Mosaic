// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32GuestDynamicLinker.h"

#if defined(_WIN32)

#include <algorithm>
#include <cstring>
#include <new>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace mosaic::runtime::detail {
namespace {
core::Status lockFailure(std::string_view operation) {
    return core::Status::error(core::StatusCode::InternalError,
                               "dynamic guest linker " + std::string(operation) +
                                   " lock failed");
}
}  // namespace

core::Status Win32GuestDynamicLinker::configure(Win32GuestDynamicLoader loader) {
    try {
        std::lock_guard lock(mutex_);
        loader_ = std::move(loader);
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "dynamic guest linker configuration exhausted host memory");
    } catch (const std::system_error&) {
        return lockFailure("configuration");
    }
}

core::Status Win32GuestDynamicLinker::snapshot(Win32GuestDynamicLoader& loader) const {
    try {
        std::lock_guard lock(mutex_);
        loader = loader_;
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "dynamic guest linker snapshot exhausted host memory");
    } catch (const std::system_error&) {
        return lockFailure("snapshot");
    }
}

core::Status Win32GuestDynamicLinker::errorSlotForCurrentThread(size_t& slot) {
    const auto thread = std::this_thread::get_id();
    const auto found = errorSlots_.find(thread);
    if (found != errorSlots_.end()) {
        slot = found->second;
        return core::Status::ok();
    }
    if (nextErrorSlot_ >= kMaximumErrorThreads) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "dynamic guest linker exhausted per-thread error slots");
    }
    try {
        const size_t assigned = nextErrorSlot_;
        errorSlots_.emplace(thread, assigned);
        ++nextErrorSlot_;
        slot = assigned;
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "dynamic guest linker error-slot allocation failed");
    } catch (const std::length_error&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "dynamic guest linker error-slot table exceeds host limits");
    }
}

core::Status Win32GuestDynamicLinker::setError(std::string_view message) {
    try {
        std::lock_guard lock(mutex_);
        size_t slot = 0;
        auto status = errorSlotForCurrentThread(slot);
        if (!status) return status;
        char* destination = errorArena_.data() + slot * kErrorSlotSize;
        const size_t length = std::min(message.size(), kErrorSlotSize - 1U);
        std::memcpy(destination, message.data(), length);
        destination[length] = '\0';
        errorPending_[slot] = true;
        return core::Status::ok();
    } catch (const std::system_error&) {
        return lockFailure("error update");
    }
}

core::Status Win32GuestDynamicLinker::consumeError(uint64_t& address) {
    address = 0;
    try {
        std::lock_guard lock(mutex_);
        const auto found = errorSlots_.find(std::this_thread::get_id());
        if (found == errorSlots_.end() || !errorPending_[found->second]) {
            return core::Status::ok();
        }
        const size_t slot = found->second;
        address = reinterpret_cast<uint64_t>(
            errorArena_.data() + slot * kErrorSlotSize);
        errorPending_[slot] = false;
        return core::Status::ok();
    } catch (const std::system_error&) {
        return lockFailure("error lookup");
    }
}

core::Status Win32GuestDynamicLinker::registerRemoveImageCallback(uint64_t callback) {
    try {
        std::lock_guard lock(mutex_);
        if (removeImageCallbacks_.size() >= kMaximumRemoveImageCallbacks) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "dyld remove-image callback limit exceeded");
        }
        removeImageCallbacks_.push_back(callback);
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "dyld remove-image callback storage exhausted host memory");
    } catch (const std::length_error&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "dyld remove-image callback storage exceeds host limits");
    } catch (const std::system_error&) {
        return lockFailure("callback registration");
    }
}

}  // namespace mosaic::runtime::detail

#endif
