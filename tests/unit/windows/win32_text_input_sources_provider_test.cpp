// Mosaic — Win32 Carbon Text Input Sources provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32TextInputSourcesProvider.h"
#include "windows/Win32FoundationProvider.h"
#include "windows/Win32CoreFoundationRuntime.h"

#include <array>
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
    require(runtime::isWin32TextInputSourcesInstallName("@rpath/M2.framework/M2"),
            "M2 is recognized as Text Input Sources");
    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");

    const auto cfData = runtime::win32CoreFoundationRuntimeData();
    const auto tisData = runtime::win32TextInputSourcesRuntimeData();
    require(cfData.arenaAddress != 0 && cfData.arenaSize != 0,
            "CoreFoundation arena is available");
    require(tisData.address != 0 && tisData.size != 0,
            "TIS data slots are available");

    std::array<uint8_t, 512> scratch{};
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {cfData.arenaAddress, reinterpret_cast<uint8_t*>(cfData.arenaAddress),
         cfData.arenaSize,
         mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write},
        {tisData.address, reinterpret_cast<uint8_t*>(tisData.address), tisData.size,
         mosaic::exec::GuestMemoryAccess::Read},
        {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(), scratch.size(),
         mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write}};
    auto invokeTIS = [&](std::string_view symbol, std::array<uint64_t, 8> args) {
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32TextInputSourcesProviderSymbol(
            symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "TIS symbol binds");
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "TIS trampoline executes");
        return result.x0;
    };

    auto invokeFoundation = [&](std::string_view symbol, std::array<uint64_t, 8> args) {
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32FoundationProviderSymbol(
            symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "Foundation symbol binds");
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "Foundation trampoline executes");
        return result.x0;
    };

    uint64_t localizedSlot = 0;
    bool handled = false;
    auto status = runtime::resolveWin32TextInputSourcesProviderSymbol(
        "_kTISPropertyLocalizedName", localizedSlot, handled);
    require(status && handled && localizedSlot != 0,
            "localized-name data symbol resolves");
    const uint64_t localizedKey = *reinterpret_cast<const uint64_t*>(localizedSlot);
    require(localizedKey != 0, "localized-name key points to a CFString");
    const uint64_t source = invokeTIS("_TISCopyCurrentKeyboardInputSource", {});
    require(source != 0, "current keyboard input source is non-null");
    const uint64_t localizedName = invokeTIS(
        "_TISGetInputSourceProperty", {source, localizedKey});
    require(localizedName != 0, "localized-name property is available");

    const uint64_t scratchAddress = reinterpret_cast<uint64_t>(scratch.data());
    require(invokeFoundation("_CFStringGetCString",
                             {localizedName, scratchAddress, scratch.size(), 0x08000100ULL}) == 1,
            "localized name converts to UTF-8");
    require(!std::string_view(reinterpret_cast<const char*>(scratch.data())).empty(),
            "localized name is non-empty");

    require(invokeTIS("_TISCopyInputMethodKeyboardLayoutOverride", {}) == 0,
            "no synthetic IME keyboard-layout override is exposed");
    require(invokeTIS("_KBGetLayoutType", {0}) == 0x414E5349U,
            "keyboard layout advertises ANSI geometry");

    uint64_t unicodeSlot = 0;
    handled = false;
    status = runtime::resolveWin32TextInputSourcesProviderSymbol(
        "_kTISPropertyUnicodeKeyLayoutData", unicodeSlot, handled);
    require(status && handled && unicodeSlot != 0,
            "unicode-layout-data key resolves even when property is unavailable");
    const uint64_t unicodeKey = *reinterpret_cast<const uint64_t*>(unicodeSlot);
    require(invokeTIS("_TISGetInputSourceProperty", {source, unicodeKey}) == 0,
            "UnicodeKeyLayoutData stays absent rather than fabricated");
    uint64_t unknown = 0;
    handled = true;
    status = runtime::bindWin32TextInputSourcesProviderSymbol(
        "_DefinitelyMissingTISSymbol", bridge, unknown, handled);
    require(status && !handled && unknown == 0,
            "unknown TIS symbols stay fail-closed");

    std::cout << "Win32 Text Input Sources provider contracts passed\n";
    return 0;
}
