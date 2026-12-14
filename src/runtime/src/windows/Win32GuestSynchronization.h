// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include <mosaic/core/Status.h>
#include <mosaic/process/CommandLimits.h>

namespace mosaic::runtime::detail {

class Win32GuestSynchronization {
public:
    Win32GuestSynchronization();
    ~Win32GuestSynchronization();
    Win32GuestSynchronization(const Win32GuestSynchronization&) = delete;
    Win32GuestSynchronization& operator=(const Win32GuestSynchronization&) = delete;

    static constexpr size_t kMaximumMutexes = MOSAIC_COMMAND_MAX_VECTOR_ENTRIES;
    static constexpr size_t kMaximumConditions = MOSAIC_COMMAND_MAX_VECTOR_ENTRIES;

    core::Status mutexInit(uint64_t address, int& result);
    core::Status mutexDestroy(uint64_t address, int& result);
    core::Status mutexLock(uint64_t address, bool tryOnly, int& result);
    core::Status mutexUnlock(uint64_t address, int& result);

    core::Status conditionBroadcast(uint64_t address, int& result);
    core::Status conditionWait(uint64_t conditionAddress, uint64_t mutexAddress, int& result);
    // `pthread_cond_timedwait` takes the Darwin absolute CLOCK_REALTIME deadline
    // split into its two 64-bit timespec fields.
    core::Status conditionTimedWait(uint64_t conditionAddress,
                                    uint64_t mutexAddress,
                                    int64_t deadlineSeconds,
                                    int64_t deadlineNanoseconds,
                                    int& result);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace mosaic::runtime::detail
