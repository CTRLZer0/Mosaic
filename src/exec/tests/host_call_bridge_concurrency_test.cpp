// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/exec/AArch64HostCallBridge.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

namespace {
void require(bool condition, const char* message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
}  // namespace

int main() {
    mosaic::exec::AArch64HostCallBridge bridge;
    uint64_t publishedAddress = 0;
    auto status = bridge.bind("race", [](auto& registers) {
        ++registers[0];
        return mosaic::core::Status::ok();
    }, publishedAddress);
    require(status && publishedAddress != 0, "initial bridge handler binds");

    uint64_t incompatibleAddress = 0;
    status = bridge.bindTailCall("race", {}, [](auto&) {
        return mosaic::core::Status::ok();
    }, incompatibleAddress);
    require(!status, "published trampoline mode cannot change");

    std::atomic<bool> start{false};
    std::atomic<bool> failed{false};
    std::thread dispatchThread([&] {
        while (!start.load(std::memory_order_acquire)) {}
        for (size_t index = 0; index < 20000; ++index) {
            mosaic::exec::AArch64GuestServiceCallFrame frame{};
            const auto dispatched = bridge.dispatch(
                mosaic::exec::AArch64HostCallBridge::kFirstService, frame);
            if (!dispatched) failed.store(true, std::memory_order_release);
        }
    });

    std::thread bindThread([&] {
        start.store(true, std::memory_order_release);
        for (size_t index = 0; index < 2000; ++index) {
            uint64_t address = 0;
            auto rebound = bridge.bind("race", [index](auto& registers) {
                registers[0] = index;
                return mosaic::core::Status::ok();
            }, address);
            if (!rebound || address != publishedAddress) {
                failed.store(true, std::memory_order_release);
                break;
            }
            if (index < 1000) {
                const std::string identity = "extra-" + std::to_string(index);
                rebound = bridge.bind(identity, [](auto&) {
                    return mosaic::core::Status::ok();
                }, address);
                if (!rebound) failed.store(true, std::memory_order_release);
            }
        }
    });

    dispatchThread.join();
    bindThread.join();
    require(!failed.load(std::memory_order_acquire),
            "concurrent bind and dispatch remain consistent");
    require(bridge.addressFor("race") == publishedAddress,
            "published bridge address remains stable");
    require(bridge.size() == 1001, "all unique handlers remain registered");
    std::cout << "AArch64 host-call bridge concurrency contracts passed\n";
    return 0;
}
