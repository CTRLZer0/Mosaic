// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32GuestDynamicLinker.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
}

int main() {
    namespace runtime = mosaic::runtime::detail;
    runtime::Win32GuestDynamicLinker linker;

    std::atomic<int> ready{0};
    std::string first, second;
    auto worker = [&](std::string_view message, std::string& output) {
        auto status = linker.setError(message);
        require(static_cast<bool>(status), "thread-local dlerror is stored");
        ready.fetch_add(1, std::memory_order_release);
        while (ready.load(std::memory_order_acquire) != 2) std::this_thread::yield();
        uint64_t address = 0;
        status = linker.consumeError(address);
        require(static_cast<bool>(status) && address != 0,
                "thread-local dlerror is returned");
        output = reinterpret_cast<const char*>(address);
        address = 1;
        status = linker.consumeError(address);
        require(static_cast<bool>(status) && address == 0,
                "dlerror consumes only the current thread's pending error");
    };

    std::thread a(worker, "thread-one", std::ref(first));
    std::thread b(worker, "thread-two", std::ref(second));
    a.join();
    b.join();
    require(first == "thread-one" && second == "thread-two",
            "guest threads cannot overwrite each other's dlerror buffer");

    for (size_t index = 0; index < runtime::Win32GuestDynamicLinker::kMaximumRemoveImageCallbacks;
         ++index) {
        auto status = linker.registerRemoveImageCallback(0x1000U + index);
        require(static_cast<bool>(status), "remove-image callback fits within the bounded registry");
    }
    const auto overflow = linker.registerRemoveImageCallback(0xdeadbeefU);
    require(!overflow && overflow.code == mosaic::core::StatusCode::ResourceExhausted,
            "remove-image callback registry fails closed at its limit");

    std::cout << "Win32 guest dynamic-linker contracts passed\n";
    return 0;
}
