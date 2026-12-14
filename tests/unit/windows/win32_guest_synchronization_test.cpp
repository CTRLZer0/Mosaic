// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32GuestSynchronization.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <thread>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}

void requireStatus(const mosaic::core::Status& status, std::string_view message) {
    if (status) return;
    std::cerr << "failure: " << message << " (" << status.message << ")\n";
    std::exit(1);
}
}  // namespace

int main() {
    namespace runtime = mosaic::runtime::detail;
    runtime::Win32GuestSynchronization synchronization;
    constexpr uint64_t kMutex = 0x1000;
    constexpr uint64_t kCondition = 0x2000;
    constexpr int kEPERM = 1;
    constexpr int kEINVAL = 22;
    constexpr int kETIMEDOUT = 60;
    int result = 0;

    auto status = synchronization.mutexInit(kMutex, result);
    requireStatus(status, "mutex initializes");
    require(result == 0, "mutex initializes");
    status = synchronization.mutexUnlock(kMutex, result);
    requireStatus(status, "unlock by a non-owner fails cleanly");
    require(result == kEPERM,
            "unlock by a non-owner fails with EPERM instead of invoking host UB");

    // A deadline in the past times out, and the mutex is reacquired.
    requireStatus(synchronization.mutexLock(kMutex, false, result),
                  "mutex locks for the timeout wait");
    require(result == 0, "mutex locks for the timeout wait");
    status = synchronization.conditionTimedWait(kCondition, kMutex, 0, 0, result);
    requireStatus(status, "past-deadline timed wait executes");
    require(result == kETIMEDOUT, "a deadline in the past reports ETIMEDOUT");
    status = synchronization.mutexUnlock(kMutex, result);
    requireStatus(status, "mutex unlocks after the timeout");
    require(result == 0, "timed wait reacquires the mutex after timing out");

    // An out-of-range tv_nsec is rejected before the mutex is released.
    requireStatus(synchronization.mutexLock(kMutex, false, result),
                  "mutex locks for the invalid-nanoseconds wait");
    status = synchronization.conditionTimedWait(
        kCondition, kMutex, 0, 1'000'000'000, result);
    requireStatus(status, "invalid-nanoseconds wait executes");
    require(result == kEINVAL, "a tv_nsec outside [0, 1e9) reports EINVAL");
    status = synchronization.mutexUnlock(kMutex, result);
    requireStatus(status, "mutex unlocks after the invalid deadline");
    require(result == 0,
            "an invalid deadline leaves the mutex held rather than releasing it");

    // POSIX requires the caller to own the mutex.
    status = synchronization.conditionTimedWait(kCondition, kMutex, 0, 0, result);
    requireStatus(status, "timed wait without ownership executes");
    require(result == kEPERM,
            "a timed wait requires the calling thread to own the mutex");

    // A broadcast from another thread wakes a future-deadline wait. The helper
    // keeps broadcasting until the waiter returns, so the notification cannot
    // be lost before the host condition variable starts waiting.
    const auto now = std::chrono::system_clock::now();
    const auto sinceEpoch = (now + std::chrono::seconds(30)).time_since_epoch();
    const int64_t futureSeconds =
        std::chrono::duration_cast<std::chrono::seconds>(sinceEpoch).count();
    const int64_t futureNanoseconds =
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            sinceEpoch - std::chrono::seconds(futureSeconds)).count();
    requireStatus(synchronization.mutexLock(kMutex, false, result),
                  "mutex locks for the signalled wait");
    require(result == 0, "mutex locks for the signalled wait");
    std::atomic<bool> finished{false};
    std::thread broadcaster([&]() {
        while (!finished.load()) {
            int broadcastResult = 0;
            const auto broadcastStatus =
                synchronization.conditionBroadcast(kCondition, broadcastResult);
            if (!broadcastStatus || broadcastResult != 0) {
                std::cerr << "failure: helper broadcast failed\n";
                std::exit(1);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    status = synchronization.conditionTimedWait(
        kCondition, kMutex, futureSeconds, futureNanoseconds, result);
    requireStatus(status, "signalled timed wait executes");
    require(result == 0, "a broadcast before the deadline wakes the waiter");
    finished.store(true);
    broadcaster.join();
    status = synchronization.mutexUnlock(kMutex, result);
    requireStatus(status, "mutex unlocks after the signalled wait");
    require(result == 0, "the signalled wait leaves the mutex held");

    status = synchronization.mutexDestroy(kMutex, result);
    requireStatus(status, "mutex destroys");
    require(result == 0, "mutex destroys after the waits");
}
