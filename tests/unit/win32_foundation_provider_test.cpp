// Mosaic — Win32 Foundation provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32FoundationProvider.h"
#include "Win32CoreFoundationRuntime.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string_view>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
}

int main() {
    namespace objc = mosaic::objc;
    namespace runtime = mosaic::runtime::detail;

    require(runtime::isWin32FoundationInstallName("@rpath/MY.framework/MY"),
            "MY is recognized as the Windows Foundation provider");
    require(runtime::isWin32FoundationInstallName("@rpath/MS.framework/MS"),
            "MS participates in the shared Foundation class surface");
    require(runtime::isWin32FoundationInstallName(
                "/System/Library/Frameworks/Foundation.framework/Foundation"),
            "Foundation install name is recognized");
    uint64_t classAddress = 0;
    bool handled = false;
    auto status = runtime::resolveWin32FoundationProviderSymbol(
        "_OBJC_CLASS_$_NSString", classAddress, handled);
    require(status && handled && classAddress != 0,
            "NSString class resolves through the Foundation provider");
    require(classAddress == reinterpret_cast<uint64_t>(objc::nativeClass("NSString")),
            "NSString identity is shared with libobjc2");

    void* nsObject = objc::nativeClass("NSObject");
    require(nsObject != nullptr && objc::isWindowsHostSubclassOf(
                reinterpret_cast<void*>(classAddress), nsObject),
            "NSString preserves the libobjc2 NSObject superclass");

    uint64_t metaAddress = 0;
    handled = false;
    status = runtime::resolveWin32FoundationProviderSymbol(
        "_OBJC_METACLASS_$_NSString", metaAddress, handled);
    require(status && handled && metaAddress != 0,
            "NSString metaclass resolves through the shared runtime");
    require(metaAddress == reinterpret_cast<uint64_t>(objc::nativeMetaClass("NSString")),
            "NSString metaclass identity is shared with libobjc2");
    uint64_t mutableAddress = 0;
    handled = false;
    status = runtime::resolveWin32FoundationProviderSymbol(
        "_OBJC_CLASS_$_NSMutableString", mutableAddress, handled);
    require(status && handled && mutableAddress != 0,
            "NSMutableString class resolves through the Foundation provider");
    require(objc::isWindowsHostSubclassOf(
                reinterpret_cast<void*>(mutableAddress),
                reinterpret_cast<void*>(classAddress)),
            "NSMutableString preserves the NSString superclass");

    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available for CoreFoundation contracts");
    const auto cfData = runtime::win32CoreFoundationRuntimeData();
    require(cfData.arenaAddress != 0 && cfData.arenaSize != 0,
            "CoreFoundation guest arena is available");
    std::array<uint8_t, 128> scratch{};
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {cfData.arenaAddress, reinterpret_cast<uint8_t*>(cfData.arenaAddress),
         cfData.arenaSize, mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write},
        {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(), scratch.size(),
         mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write}};

    auto invoke = [&](std::string_view symbol, std::array<uint64_t, 8> args) {
        uint64_t entry = 0;
        bool callHandled = false;
        auto bindStatus = runtime::bindWin32FoundationProviderSymbol(
            symbol, bridge, entry, callHandled);
        require(bindStatus && callHandled && entry != 0,
                "CoreFoundation symbol binds through the MS provider");
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        auto invokeStatus = executor->invoke(call, memory, result);
        if (!invokeStatus) std::cerr << "CF invoke failed: " << invokeStatus.message << '\n';
        require(static_cast<bool>(invokeStatus), "CoreFoundation trampoline executes through Dynarmic");
        return result.x0;
    };

    const uint64_t languages = invoke("_CFLocaleCopyPreferredLanguages", {});
    require(languages != 0, "preferred languages returns a CFArray");
    require(invoke("_CFArrayGetCount", {languages}) == 1,
            "preferred languages array contains one language");
    const uint64_t language = invoke("_CFArrayGetValueAtIndex", {languages, 0});
    require(language != 0, "preferred language is addressable");
    const uint64_t scratchAddress = reinterpret_cast<uint64_t>(scratch.data());
    require(invoke("_CFStringGetCString",
                   {language, scratchAddress, scratch.size(), 0x08000100ULL}) == 1,
            "preferred language converts to UTF-8");
    require(std::string_view(reinterpret_cast<char*>(scratch.data())) == "en",
            "preferred language content is en");

    alignas(8) std::array<uint8_t, 64> constantString{};
    const uint64_t constantAddress = reinterpret_cast<uint64_t>(constantString.data());
    const uint64_t bytesAddress = constantAddress + 32;
    const int64_t constantLength = 5;
    std::memcpy(constantString.data() + 16, &bytesAddress, sizeof(bytesAddress));
    std::memcpy(constantString.data() + 24, &constantLength, sizeof(constantLength));
    std::memcpy(constantString.data() + 32, "hello", 5);
    memory.push_back({constantAddress, constantString.data(), constantString.size(),
                      mosaic::exec::GuestMemoryAccess::Read});
    scratch.fill(0);
    require(invoke("_CFStringGetCString",
                   {constantAddress, scratchAddress, scratch.size(), 0x08000100ULL}) == 1,
            "Mach-O constant CFString converts through the shared runtime");
    require(std::string_view(reinterpret_cast<char*>(scratch.data())) == "hello",
            "constant CFString content is decoded from guest memory");

    uint64_t unknown = 0;
    handled = true;
    status = runtime::resolveWin32FoundationProviderSymbol(
        "_NSLog", unknown, handled);
    require(status && !handled && unknown == 0,
            "Foundation functions stay fail-closed until typed semantics exist");

    std::cout << "Win32 Foundation provider contracts passed\n";
    return 0;
}
