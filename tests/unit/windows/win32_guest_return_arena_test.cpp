// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32GuestReturnArena.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
}  // namespace

int main() {
    namespace runtime = mosaic::runtime::detail;
    runtime::Win32GuestReturnArena arena;

    uint64_t alpha = 0, alphaAgain = 0, beta = 0;
    auto status = arena.store("alpha", alpha);
    require(static_cast<bool>(status) && alpha != 0, "first return string is stored");
    status = arena.store("alpha", alphaAgain);
    require(static_cast<bool>(status) && alphaAgain == alpha,
            "identical return strings reuse stable storage");
    status = arena.store("beta", beta);
    require(static_cast<bool>(status) && beta != 0 && beta != alpha,
            "distinct return strings get distinct stable storage");

    std::vector<std::thread> threads;
    std::vector<uint64_t> addresses(8, 0);
    for (size_t index = 0; index < addresses.size(); ++index) {
        threads.emplace_back([&, index] {
            const std::string value = "thread-" + std::to_string(index);
            for (size_t iteration = 0; iteration < 1000; ++iteration) {
                uint64_t address = 0;
                const auto result = arena.store(value, address);
                require(static_cast<bool>(result) && address != 0,
                        "concurrent return string storage succeeds");
                if (iteration == 0) addresses[index] = address;
                require(address == addresses[index],
                        "concurrent interning keeps each string stable");
            }
        });
    }
    for (auto& thread : threads) thread.join();
    for (size_t index = 0; index < addresses.size(); ++index) {
        const std::string expected = "thread-" + std::to_string(index);
        require(std::string_view(reinterpret_cast<const char*>(addresses[index])) == expected,
                "concurrent return string contents remain intact");
    }

    status = arena.reset();
    require(static_cast<bool>(status), "return arena reset succeeds");
    require(*reinterpret_cast<const char*>(alpha) == '\0',
            "reset clears stale guest-visible return data");
    uint64_t alphaAfterReset = 0;
    status = arena.store("alpha", alphaAfterReset);
    require(static_cast<bool>(status) && alphaAfterReset == arena.address(),
            "reset restarts allocation from the arena base");

    std::string oversized(runtime::Win32GuestReturnArena::kCapacity, 'x');
    uint64_t oversizedAddress = 1;
    status = arena.store(oversized, oversizedAddress);
    require(!status && status.code == mosaic::core::StatusCode::ResourceExhausted &&
                oversizedAddress == 0,
            "oversized return strings fail closed before copying");

    std::cout << "Win32 guest return-arena contracts passed\n";
    return 0;
}
