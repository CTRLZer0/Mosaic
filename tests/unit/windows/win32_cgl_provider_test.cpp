// Mosaic — Win32 CGL provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32CGLProvider.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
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
    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");

    std::array<uint8_t, 4096> scratch{};
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(), scratch.size(),
         mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write}};

    auto invoke = [&](std::string_view symbol, std::array<uint64_t, 8> args) {
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32CGLProviderSymbol(symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "CGL symbol binds");
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "CGL trampoline executes");
        return result.x0;
    };

    const uint64_t pixelFormatOut = reinterpret_cast<uint64_t>(scratch.data() + 128);
    const uint64_t countOut = reinterpret_cast<uint64_t>(scratch.data() + 144);
    require(invoke("_CGLChoosePixelFormat", {0, pixelFormatOut, countOut}) == 0,
            "CGLChoosePixelFormat succeeds");
    uint64_t pixelFormat = 0;
    int32_t count = 0;
    std::memcpy(&pixelFormat, scratch.data() + 128, sizeof(pixelFormat));
    std::memcpy(&count, scratch.data() + 144, sizeof(count));
    require(pixelFormat != 0 && count == 1, "pixel format handle is returned");

    const uint64_t contextOut = reinterpret_cast<uint64_t>(scratch.data() + 160);
    require(invoke("_CGLCreateContext", {pixelFormat, 0, contextOut}) == 0,
            "CGLCreateContext succeeds");
    uint64_t context = 0;
    std::memcpy(&context, scratch.data() + 160, sizeof(context));
    require(context != 0, "context handle is returned");
    require(invoke("_CGLSetCurrentContext", {context}) == 0,
            "CGLSetCurrentContext makes the native context current");
    require(invoke("_CGLGetCurrentContext", {}) == context,
            "CGLGetCurrentContext returns the guest-visible handle");

    const uint64_t screenOut = reinterpret_cast<uint64_t>(scratch.data() + 176);
    require(invoke("_CGLGetVirtualScreen", {context, screenOut}) == 0,
            "CGLGetVirtualScreen succeeds");
    int32_t screen = -1;
    std::memcpy(&screen, scratch.data() + 176, sizeof(screen));
    require(screen == 0, "single virtual screen is reported");

    require(invoke("_CGLSetCurrentContext", {0}) == 0,
            "null CGL context clears the current target");
    require(invoke("_CGLDestroyContext", {context}) == 0,
            "CGLDestroyContext releases the native context");
    require(invoke("_CGLDestroyPixelFormat", {pixelFormat}) == 0,
            "CGLDestroyPixelFormat releases the pixel format");
    uint64_t unknown = 0;
    bool handled = true;
    auto status = runtime::bindWin32CGLProviderSymbol(
        "_DefinitelyMissingCGLSymbol", bridge, unknown, handled);
    require(status && !handled && unknown == 0,
            "unknown CGL symbols stay fail-closed");

    std::cout << "Win32 CGL provider contracts passed\n";
    return 0;
}
