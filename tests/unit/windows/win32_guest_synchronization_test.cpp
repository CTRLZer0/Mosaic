// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32GuestSynchronization.h"

#include <atomic>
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
}  // namespace

int main() {
    namespace runtime = mosaic::runtime::detail;
    runtime::Win32GuestSynchronization synchronization;
    constexpr uint64_t kMutex = 0x1000;
    constexpr uint64_t kCondition = 0x2000;
    int result = 0;

    auto status = synchronization.mutexInit(kMutex, result);
    require(static_cast<bool>(status) && result == 0, "mutex initializes");
    status = synchronization.mutexUnlock(kMutex, result);
    require(static_cast<bool>(status) && result == 1,
            "unlock by a non-owner fails with EPERM instead of invoking host UB");
