// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32ImageIOProvider.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <thread>
#include <vector>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
}

int main() {
    namespace runtime = mosaic::runtime::detail;
    require(runtime::isWin32ImageIOInstallName(
                "/System/Library/Frameworks/ImageIO.framework/ImageIO"),
            "ImageIO install name is recognized");

    constexpr size_t kThreads = 8;
    constexpr size_t kIterations = 1000;
    std::atomic<bool> ok{true};
    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (size_t t = 0; t < kThreads; ++t) {
        threads.emplace_back([&] {
            for (size_t i = 0; i < kIterations; ++i) {
                const auto data = runtime::win32ImageIORuntimeData();
                if (data.address == 0 || data.size != 2 * sizeof(uint64_t)) {
                    ok.store(false, std::memory_order_relaxed);
                    return;
                }
                uint64_t address = 0;
                bool handled = false;
                auto status = runtime::resolveWin32ImageIOProviderSymbol(
                    "_kCGImagePropertyPixelWidth", address, handled);
                if (!status || !handled || address == 0) {
                    ok.store(false, std::memory_order_relaxed);
                    return;
                }
            }
        });
    }
    for (auto& thread : threads) thread.join();
    require(ok.load(std::memory_order_relaxed),
            "concurrent ImageIO constant initialization is stable");
    std::cout << "Win32 ImageIO provider contracts passed\n";
    return 0;
}
