// Mosaic — Win32 IOKit provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32IOKitProvider.h"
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
    namespace exec = mosaic::exec;
    namespace runtime = mosaic::runtime::detail;
    require(runtime::isWin32IOKitInstallName("@rpath/MI.framework/MI"),
            "MI facade is recognized as IOKit");
    require(runtime::isWin32IOKitInstallName(
                "/System/Library/Frameworks/IOKit.framework/IOKit"),
            "IOKit framework install name is recognized");

    exec::AArch64HostCallBridge bridge;
    auto executor = exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");
    std::array<uint8_t, 1024> scratch{};
    const auto ioData = runtime::win32IOKitProviderData();
    const auto cfData = runtime::win32CoreFoundationRuntimeData();
    std::vector<exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(), scratch.size(),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
        {ioData.address, reinterpret_cast<uint8_t*>(ioData.address), ioData.size,
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
        {cfData.arenaAddress, reinterpret_cast<uint8_t*>(cfData.arenaAddress),
         cfData.arenaSize, exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write}};
    auto invokeIOKit = [&](std::string_view symbol,
                           std::array<uint64_t, 8> args) {
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32IOKitProviderSymbol(
            symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "IOKit symbol binds");
        memory[0] = bridge.memoryRegion();
        exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.serviceDispatcher = &bridge;
        exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "IOKit trampoline executes");
        return result.x0;
    };

    std::memcpy(scratch.data(), "IOPlatformExpertDevice", 23);
    const uint64_t matching = invokeIOKit(
        "_IOServiceMatching",
        {reinterpret_cast<uint64_t>(scratch.data())});
    require(matching != 0, "IOServiceMatching creates a matching object");
    const uint64_t service = invokeIOKit(
        "_IOServiceGetMatchingService", {0, matching});
    require(service != 0, "IOPlatformExpertDevice resolves to a service");

    const uint64_t uuidKey =
        runtime::win32CoreFoundationCreateString("IOPlatformUUID");
    require(uuidKey != 0, "CoreFoundation creates IOKit property key");
    const uint64_t uuid = invokeIOKit(
        "_IORegistryEntryCreateCFProperty", {service, uuidKey, 0, 0});
    require(uuid != 0, "IOPlatformUUID is exposed as a CF object");

    std::memcpy(scratch.data() + 128, "IODeviceTree:/options", 22);
    const uint64_t options = invokeIOKit(
        "_IORegistryEntryFromPath",
        {0, reinterpret_cast<uint64_t>(scratch.data() + 128)});
    require(options != 0, "IODeviceTree options entry resolves");
    require(invokeIOKit("_IOObjectRelease", {service}) == 0,
            "IOObjectRelease accepts provider handles");
    uint64_t cfEntry = 0;
    bool cfHandled = false;
    auto status = runtime::bindWin32CoreFoundationSymbol(
        "_CFStringGetCString", bridge, cfEntry, cfHandled);
    require(status && cfHandled && cfEntry != 0, "CFStringGetCString binds");
    memory[0] = bridge.memoryRegion();
    exec::AArch64GuestCall cfCall;
    cfCall.entryPoint = cfEntry;
    cfCall.arguments = {uuid, reinterpret_cast<uint64_t>(scratch.data() + 256),
                        128, 0x08000100U};
    cfCall.argumentCount = 4;
    cfCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult cfResult;
    status = executor->invoke(cfCall, memory, cfResult);
    require(status && cfResult.x0 == 1,
            "IOKit CF property converts through CoreFoundation");
    require(std::string_view(reinterpret_cast<char*>(scratch.data() + 256)) ==
                "00000000-0000-4000-8000-000000000001",
            "IOPlatformUUID is deterministic and guest-readable");

    std::cout << "Win32 IOKit provider contracts passed\n";
    return 0;
}
