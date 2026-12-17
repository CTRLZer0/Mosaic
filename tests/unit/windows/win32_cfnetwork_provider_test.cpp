// Mosaic ? Win32 CFNetwork provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32CFNetworkProvider.h"
#include "windows/Win32CoreFoundationRuntime.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <string>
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
    namespace runtime = mosaic::runtime::detail;
    require(runtime::isWin32CFNetworkInstallName("@rpath/CFN.framework/CFN"),
            "CFN compatibility install name is recognized");
    require(runtime::isWin32CFNetworkInstallName(
                "/System/Library/Frameworks/CFNetwork.framework/CFNetwork"),
            "CFNetwork install name is recognized");

    const auto cfData = runtime::win32CoreFoundationRuntimeData();
    const auto networkData = runtime::win32CFNetworkRuntimeData();
    require(cfData.arenaAddress != 0 && cfData.arenaSize != 0,
            "CoreFoundation arena is available");
    require(networkData.address != 0 && networkData.size != 0,
            "CFNetwork data slots are available");

    for (const auto& [symbol, expected] : std::array{
             std::pair{"_kCFNetworkProxiesExceptionsList", "ExceptionsList"},
             std::pair{"_kCFNetworkProxiesHTTPProxy", "HTTPProxy"},
             std::pair{"_kCFProxyTypeNone", "kCFProxyTypeNone"}}) {
        uint64_t slot = 0;
        bool handled = false;
        auto status = runtime::resolveWin32CFNetworkProviderSymbol(symbol, slot, handled);
        require(status && handled && slot != 0, "CFNetwork constant resolves");
        const uint64_t token = *reinterpret_cast<const uint64_t*>(slot);
        mosaic::exec::AArch64GuestServiceCallFrame frame{};
        std::string value;
        require(runtime::win32CoreFoundationStringValue(frame, token, value),
                "CFNetwork constant points to a CoreFoundation string");
        require(value == expected, "CFNetwork constant preserves canonical macOS value");
    }

    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {cfData.arenaAddress, reinterpret_cast<uint8_t*>(cfData.arenaAddress),
         cfData.arenaSize,
         mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write},
        {networkData.address, reinterpret_cast<uint8_t*>(networkData.address), networkData.size,
         mosaic::exec::GuestMemoryAccess::Read}};

    auto invoke = [&](auto binder, std::string_view symbol, std::array<uint64_t, 8> args) {
        uint64_t entry = 0;
        bool handled = false;
        auto status = binder(symbol, bridge, entry, handled);
        require(status && handled && entry != 0,
                "provider symbol binds: " + std::string(symbol) + " (" +
                    status.message + ")");
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "provider trampoline executes");
        return result.x0;
    };

    const uint64_t dictionary = invoke(runtime::bindWin32CFNetworkProviderSymbol,
                                       "_CFNetworkCopySystemProxySettings", {});
    require(dictionary != 0, "system proxy settings return a real CFDictionary");
    const uint64_t dictionaryType = invoke(runtime::bindWin32CoreFoundationSymbol,
                                           "_CFDictionaryGetTypeID", {});
    require(dictionaryType != 0, "CFDictionary type ID is nonzero");
    require(invoke(runtime::bindWin32CoreFoundationSymbol, "_CFGetTypeID", {dictionary}) ==
                dictionaryType,
            "system proxy settings have CFDictionary identity");
    require(invoke(runtime::bindWin32CFNetworkProviderSymbol,
                   "_CFNetworkExecuteProxyAutoConfigurationURL", {}) == 0,
            "PAC capability absence is reported as a null run-loop source");

    {
        uint64_t sessionClass = 0;
        bool handled = false;
        auto status = runtime::bindWin32CFNetworkProviderSymbol(
            "_OBJC_CLASS_$_NSURLSession", bridge, sessionClass, handled);
        require(status && handled && sessionClass != 0 &&
                    sessionClass == reinterpret_cast<uint64_t>(
                        mosaic::objc::nativeClass("NSURLSession")),
                "CFNetwork ObjC class resolves to the libobjc2 class object");
        uint64_t sessionMeta = 0;
        handled = false;
        status = runtime::bindWin32CFNetworkProviderSymbol(
            "_OBJC_METACLASS_$_NSURLSession", bridge, sessionMeta, handled);
        require(status && handled && sessionMeta != 0 &&
                    sessionMeta != sessionClass,
                "CFNetwork ObjC metaclass resolves distinctly");
        const uint64_t missingRequest = invoke(
            runtime::bindWin32CFNetworkProviderSymbol,
            "_CFHTTPMessageCreateRequest", {0, 0, 0, 0});
        require(missingRequest == 0,
                "CFHTTPMessageCreateRequest fails closed without a backend");
        require(invoke(runtime::bindWin32CFNetworkProviderSymbol,
                       "_CFHTTPMessageGetResponseStatusCode", {0}) == 0,
                "CFHTTPMessageGetResponseStatusCode returns zero without a message");
        require(invoke(runtime::bindWin32CFNetworkProviderSymbol,
                       "_CFHTTPMessageSetBody", {0, 0}) == 0,
                "CFHTTPMessageSetBody preserves the void contract");
    }

    uint64_t unknown = 0;
    bool handled = true;
    auto status = runtime::bindWin32CFNetworkProviderSymbol(
        "_DefinitelyMissingCFNetworkSymbol", bridge, unknown, handled);
    require(status && !handled && unknown == 0,
            "unknown CFNetwork symbols stay fail-closed");

    std::cout << "Win32 CFNetwork provider contracts passed\n";
    return 0;
}
