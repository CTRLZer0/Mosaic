// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32GuestSynchronization.h"

#include <chrono>
#include <condition_variable>
#include <limits>
#include <mutex>
#include <new>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <unordered_map>

namespace mosaic::runtime::detail {
namespace {

constexpr int kEPERM = 1;
constexpr int kENOMEM = 12;
constexpr int kEBUSY = 16;
constexpr int kEINVAL = 22;
constexpr int kETIMEDOUT = 60;

core::Status lockFailure(std::string_view operation) {
    return core::Status::error(core::StatusCode::InternalError,
                               "guest synchronization " + std::string(operation) +
                                   " lock failed");
}

}  // namespace

struct Win32GuestSynchronization::Impl {
    struct MutexState {
        std::recursive_mutex native;
        std::mutex metadata;
        std::thread::id owner{};
        size_t depth = 0;
        bool destroyed = false;
    };

    std::mutex registryMutex;
    std::unordered_map<uint64_t, std::shared_ptr<MutexState>> mutexes;
    std::unordered_map<uint64_t, std::shared_ptr<std::condition_variable_any>> conditions;

    core::Status mutexFor(uint64_t address, bool create,
                          std::shared_ptr<MutexState>& out, int& result) {
        out.reset();
        result = 0;
        if (address == 0) { result = kEINVAL; return core::Status::ok(); }
        try {
            std::lock_guard lock(registryMutex);
            const auto found = mutexes.find(address);
            if (found != mutexes.end()) { out = found->second; return core::Status::ok(); }
            if (!create) { result = kEPERM; return core::Status::ok(); }
            if (mutexes.size() >= Win32GuestSynchronization::kMaximumMutexes) {
                result = kENOMEM;
                return core::Status::ok();
            }
            auto state = std::make_shared<MutexState>();
            mutexes.emplace(address, state);
            out = std::move(state);
            return core::Status::ok();
        } catch (const std::bad_alloc&) {
            result = kENOMEM;
            return core::Status::ok();
        } catch (const std::length_error&) {
            result = kENOMEM;
            return core::Status::ok();
        } catch (const std::system_error&) {
            return lockFailure("registry");
        }
    }

    core::Status conditionFor(
        uint64_t address, std::shared_ptr<std::condition_variable_any>& out, int& result) {
        out.reset();
        result = 0;
        if (address == 0) { result = kEINVAL; return core::Status::ok(); }
        try {
            std::lock_guard lock(registryMutex);
            const auto found = conditions.find(address);
            if (found != conditions.end()) { out = found->second; return core::Status::ok(); }
            if (conditions.size() >= Win32GuestSynchronization::kMaximumConditions) {
                result = kENOMEM;
                return core::Status::ok();
            }
            auto state = std::make_shared<std::condition_variable_any>();
            conditions.emplace(address, state);
            out = std::move(state);
            return core::Status::ok();
        } catch (const std::bad_alloc&) {
            result = kENOMEM;
            return core::Status::ok();
        } catch (const std::length_error&) {
            result = kENOMEM;
            return core::Status::ok();
        } catch (const std::system_error&) {
            return lockFailure("condition registry");
        }
    }

    core::Status eraseMutex(uint64_t address,
                            const std::shared_ptr<MutexState>& expected) {
        try {
            std::lock_guard lock(registryMutex);
            const auto found = mutexes.find(address);
            if (found != mutexes.end() && found->second == expected) mutexes.erase(found);
            return core::Status::ok();
        } catch (const std::system_error&) {
            return lockFailure("mutex erase");
        }
    }

    core::Status conditionWaitInternal(
        uint64_t conditionAddress, uint64_t mutexAddress,
        const std::chrono::system_clock::time_point* deadline, int& result) {
        std::shared_ptr<std::condition_variable_any> condition;
        auto status = conditionFor(conditionAddress, condition, result);
        if (!status || result != 0) return status;
        std::shared_ptr<MutexState> mutex;
        status = mutexFor(mutexAddress, false, mutex, result);
        if (!status || result != 0) return status;

        try {
            std::lock_guard metadata(mutex->metadata);
            if (mutex->destroyed || mutex->depth != 1 ||
                mutex->owner != std::this_thread::get_id()) {
                result = kEPERM;
                return core::Status::ok();
            }
            mutex->owner = {};
            mutex->depth = 0;
        } catch (const std::system_error&) {
            return lockFailure("condition wait metadata release");
        }

        try {
            std::unique_lock nativeLock(mutex->native, std::adopt_lock);
            bool timedOut = false;
            if (deadline == nullptr) {
                condition->wait(nativeLock);
            } else {
                timedOut = condition->wait_until(nativeLock, *deadline) ==
                    std::cv_status::timeout;
            }
            {
                std::lock_guard metadata(mutex->metadata);
                if (mutex->destroyed) {
                    result = kEINVAL;
                    return core::Status::ok();
                }
                mutex->owner = std::this_thread::get_id();
                mutex->depth = 1;
            }
            nativeLock.release();
            // The mutex has been reacquired even when the deadline expired;
            // ETIMEDOUT is the wait result, not a lock failure.
            if (timedOut) result = kETIMEDOUT;
            return core::Status::ok();
        } catch (const std::system_error&) {
            return lockFailure("condition wait");
        }
    }
};

Win32GuestSynchronization::Win32GuestSynchronization() : impl_(std::make_unique<Impl>()) {}
Win32GuestSynchronization::~Win32GuestSynchronization() = default;

core::Status Win32GuestSynchronization::mutexInit(uint64_t address, int& result) {
    std::shared_ptr<Impl::MutexState> state;
    return impl_->mutexFor(address, true, state, result);
}
core::Status Win32GuestSynchronization::mutexDestroy(uint64_t address, int& result) {
    std::shared_ptr<Impl::MutexState> state;
    auto status = impl_->mutexFor(address, false, state, result);
    if (!status || result != 0) return status;
    try {
        std::lock_guard lock(state->metadata);
        if (state->depth != 0) { result = kEBUSY; return core::Status::ok(); }
        state->destroyed = true;
    } catch (const std::system_error&) {
        return lockFailure("mutex destroy");
    }
    return impl_->eraseMutex(address, state);
}

core::Status Win32GuestSynchronization::mutexLock(
    uint64_t address, bool tryOnly, int& result) {
    std::shared_ptr<Impl::MutexState> state;
    auto status = impl_->mutexFor(address, true, state, result);
    if (!status || result != 0) return status;
    bool acquired = false;
    try {
        if (tryOnly) acquired = state->native.try_lock();
        else { state->native.lock(); acquired = true; }
    } catch (const std::system_error&) {
        return lockFailure("mutex acquire");
    }
    if (!acquired) { result = kEBUSY; return core::Status::ok(); }
    bool rejected = false;
    try {
        std::lock_guard lock(state->metadata);
        if (state->destroyed) {
            rejected = true;
            result = kEINVAL;
        } else {
            const auto current = std::this_thread::get_id();
            if (state->depth == 0) state->owner = current;
            ++state->depth;
        }
    } catch (const std::system_error&) {
        state->native.unlock();
        return lockFailure("mutex metadata");
    }
    if (rejected) state->native.unlock();
    return core::Status::ok();
}

core::Status Win32GuestSynchronization::mutexUnlock(uint64_t address, int& result) {
    std::shared_ptr<Impl::MutexState> state;
    auto status = impl_->mutexFor(address, false, state, result);
    if (!status || result != 0) return status;
    try {
        std::lock_guard lock(state->metadata);
        if (state->destroyed || state->depth == 0 ||
            state->owner != std::this_thread::get_id()) {
            result = kEPERM;
            return core::Status::ok();
        }
        --state->depth;
        if (state->depth == 0) state->owner = {};
    } catch (const std::system_error&) {
        return lockFailure("mutex release metadata");
    }
    state->native.unlock();
    return core::Status::ok();
}
core::Status Win32GuestSynchronization::conditionBroadcast(uint64_t address, int& result) {
    std::shared_ptr<std::condition_variable_any> condition;
    auto status = impl_->conditionFor(address, condition, result);
    if (!status || result != 0) return status;
    condition->notify_all();
    return core::Status::ok();
}

core::Status Win32GuestSynchronization::conditionWait(
    uint64_t conditionAddress, uint64_t mutexAddress, int& result) {
    return impl_->conditionWaitInternal(conditionAddress, mutexAddress, nullptr, result);
}

core::Status Win32GuestSynchronization::conditionTimedWait(
    uint64_t conditionAddress, uint64_t mutexAddress,
    int64_t deadlineSeconds, int64_t deadlineNanoseconds, int& result) {
    if (deadlineNanoseconds < 0 || deadlineNanoseconds >= 1'000'000'000) {
        result = kEINVAL;
        return core::Status::ok();
    }
    // Convert the Darwin absolute timespec to a system_clock deadline with
    // saturating arithmetic; a guest cannot overflow the host time point.
    constexpr int64_t kNanosecondsPerSecond = 1'000'000'000;
    constexpr int64_t kMaximum = (std::numeric_limits<int64_t>::max)();
    constexpr int64_t kMinimum = (std::numeric_limits<int64_t>::min)();
    int64_t totalNanoseconds = 0;
    if (deadlineSeconds > kMaximum / kNanosecondsPerSecond) {
        totalNanoseconds = kMaximum;
    } else if (deadlineSeconds < kMinimum / kNanosecondsPerSecond) {
        totalNanoseconds = kMinimum;
    } else {
        totalNanoseconds = deadlineSeconds * kNanosecondsPerSecond;
        if (totalNanoseconds > kMaximum - deadlineNanoseconds) {
            totalNanoseconds = kMaximum;
        } else {
            totalNanoseconds += deadlineNanoseconds;
        }
    }
    const auto deadline = std::chrono::system_clock::time_point(
        std::chrono::duration_cast<std::chrono::system_clock::duration>(
            std::chrono::nanoseconds(totalNanoseconds)));
    return impl_->conditionWaitInternal(conditionAddress, mutexAddress, &deadline,
                                        result);
}

}  // namespace mosaic::runtime::detail
