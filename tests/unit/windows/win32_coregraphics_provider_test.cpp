// Mosaic — Win32 CoreGraphics provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32CoreGraphicsProvider.h"

#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
}

int main() {
    namespace runtime = mosaic::runtime::detail;
    require(runtime::isWin32CoreGraphicsInstallName("@rpath/MT.framework/MT"),
            "MT is recognized as CoreGraphics");

    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");
    auto invoke = [&](std::string_view symbol, uint64_t argument, size_t count) {
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32CoreGraphicsProviderSymbol(
            symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "CoreGraphics symbol binds");
        std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{bridge.memoryRegion()};
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments[0] = argument;
        call.argumentCount = count;
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "CoreGraphics trampoline executes");
        return result.x0;
    };

    const uint64_t display = invoke("_CGMainDisplayID", 0, 0);
    require(display == 1, "main display token is stable");
    require(invoke("_CGDisplayPixelsWide", display, 1) > 0,
            "main display has positive pixel width");
    require(invoke("_CGDisplayPixelsHigh", display, 1) > 0,
            "main display has positive pixel height");
    require(invoke("_CGDisplayPixelsWide", 999, 1) == 0,
            "unknown display has no pixel width");

    std::cout << "Win32 CoreGraphics provider contracts passed\n";
    return 0;
}
