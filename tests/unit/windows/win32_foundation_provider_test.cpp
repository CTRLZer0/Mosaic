// Mosaic — Win32 Foundation provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32FoundationProvider.h"
#include "windows/Win32CoreFoundationRuntime.h"
#include "windows/Win32FoundationRuntime.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string_view>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/DarwinBridgeABI.h>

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
    const auto foundationData = runtime::win32FoundationRuntimeData();
    require(foundationData.stringArenaAddress != 0 && foundationData.stringArenaSize != 0,
            "Foundation NSString arena is available");
    std::array<uint8_t, 128> scratch{};
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {cfData.arenaAddress, reinterpret_cast<uint8_t*>(cfData.arenaAddress),
         cfData.arenaSize, mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write},
        {foundationData.stringArenaAddress,
         reinterpret_cast<uint8_t*>(foundationData.stringArenaAddress),
         foundationData.stringArenaSize, mosaic::exec::GuestMemoryAccess::Read},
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

    uint64_t timeEntry = 0;
    bool timeHandled = false;
    status = runtime::bindWin32FoundationProviderSymbol(
        "_CFAbsoluteTimeGetCurrent", bridge, timeEntry, timeHandled);
    require(status && timeHandled && timeEntry != 0,
            "CFAbsoluteTimeGetCurrent binds through the CoreFoundation provider");
    memory[0] = bridge.memoryRegion();
    mosaic::exec::AArch64GuestCall timeCall;
    timeCall.entryPoint = timeEntry;
    timeCall.serviceDispatcher = &bridge;
    mosaic::exec::AArch64GuestCallResult timeResult;
    status = executor->invoke(timeCall, memory, timeResult);
    require(static_cast<bool>(status), "CFAbsoluteTimeGetCurrent executes through Dynarmic");
    double absoluteTime = 0.0;
    std::memcpy(&absoluteTime, &timeResult.v0[0], sizeof(absoluteTime));
    const double expectedAbsoluteTime = std::chrono::duration<double>(
        std::chrono::system_clock::now().time_since_epoch()).count() - 978307200.0;
    require(std::isfinite(absoluteTime) &&
                std::abs(absoluteTime - expectedAbsoluteTime) < 5.0,
            "CFAbsoluteTimeGetCurrent returns the Apple 2001-01-01 epoch in v0");

    uint64_t objcMessageEntry = 0;
    const auto objcMessageABI = mosaic::exec::darwinBridgeABIForSymbol("_objc_msgSend");
    status = bridge.bindTailCall("foundation-contract-objc_msgSend", objcMessageABI,
        [](auto& frame) {
            bool messageHandled = false;
            auto messageStatus = runtime::dispatchWin32FoundationMessage(frame, messageHandled);
            if (!messageStatus) return messageStatus;
            if (!messageHandled) return mosaic::core::Status::error(
                mosaic::core::StatusCode::Unsupported, "Foundation contract message was not handled");
            frame.scratch16 = frame.linkRegister;
            return mosaic::core::Status::ok();
        }, objcMessageEntry);
    require(status && objcMessageEntry != 0, "Foundation objc_msgSend contract binds");

    auto invokeObjc = [&](uint64_t receiver, std::string_view selector,
                          uint64_t argument = 0, uint64_t argument2 = 0,
                          uint64_t indirectResultAddress = 0) {
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = objcMessageEntry;
        call.arguments[0] = receiver;
        call.arguments[1] = objc::internSelector(selector);
        call.arguments[2] = argument;
        call.arguments[3] = argument2;
        call.argumentCount = 4;
        call.indirectResultAddress = indirectResultAddress;
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        auto invokeStatus = executor->invoke(call, memory, result);
        if (!invokeStatus) std::cerr << "Foundation objc_msgSend failed: " << invokeStatus.message << '\n';
        require(static_cast<bool>(invokeStatus), "Foundation objc_msgSend executes through Dynarmic");
        return result.x0;
    };

    runtime::win32FoundationSetProcessName("contract-guest");
    _putenv_s("MOSAIC_FOUNDATION_CONTRACT", "visible");
    uint64_t processInfoClass = 0;
    handled = false;
    status = runtime::resolveWin32FoundationProviderSymbol(
        "_OBJC_CLASS_$_NSProcessInfo", processInfoClass, handled);
    require(status && handled && processInfoClass != 0,
            "NSProcessInfo class resolves through the Foundation provider");
    const uint64_t processInfo = invokeObjc(processInfoClass, "processInfo");
    require(processInfo != 0 && processInfo == invokeObjc(processInfoClass, "processInfo"),
            "NSProcessInfo processInfo returns a stable process singleton");
    const uint64_t processName = invokeObjc(processInfo, "processName");
    require(processName != 0, "NSProcessInfo processName returns an NSString");
    const uint64_t processNameUtf8 = invokeObjc(processName, "UTF8String");
    require(processNameUtf8 != 0 &&
            std::string_view(reinterpret_cast<const char*>(processNameUtf8)) == "contract-guest",
            "NSProcessInfo processName reflects the configured guest executable name");
    _putenv_s("MOSAIC_DARWIN_OS_VERSION", "14.7.2");
    std::array<int64_t, 3> operatingSystemVersion{};
    const uint64_t operatingSystemVersionAddress =
        reinterpret_cast<uint64_t>(scratch.data());
    (void)invokeObjc(processInfo, "operatingSystemVersion", 0, 0,
                     operatingSystemVersionAddress);
    std::memcpy(operatingSystemVersion.data(), scratch.data(),
                sizeof(operatingSystemVersion));
    require(operatingSystemVersion == std::array<int64_t, 3>{14, 7, 2},
            "NSProcessInfo operatingSystemVersion writes the Darwin version through x8");
    const uint64_t environment = invokeObjc(processInfo, "environment");
    require(environment != 0, "NSProcessInfo environment returns an NSDictionary");
    const uint64_t environmentKey =
        runtime::win32FoundationStringConstant("MOSAIC_FOUNDATION_CONTRACT");
    const uint64_t environmentValue =
        invokeObjc(environment, "objectForKeyedSubscript:", environmentKey);
    require(environmentValue != 0, "NSProcessInfo environment exposes host/guest environment entries");
    const uint64_t environmentValueUtf8 = invokeObjc(environmentValue, "UTF8String");
    require(environmentValueUtf8 != 0 &&
            std::string_view(reinterpret_cast<const char*>(environmentValueUtf8)) == "visible",
            "NSProcessInfo environment values are bridged as NSString objects");

    uint64_t defaultsClass = 0;
    handled = false;
    status = runtime::resolveWin32FoundationProviderSymbol(
        "_OBJC_CLASS_$_NSUserDefaults", defaultsClass, handled);
    require(status && handled && defaultsClass != 0,
            "NSUserDefaults class resolves through the Foundation provider");
    const uint64_t defaults = invokeObjc(defaultsClass, "standardUserDefaults");
    require(defaults != 0 && defaults == invokeObjc(defaultsClass, "standardUserDefaults"),
            "standardUserDefaults returns a stable process singleton");
    const uint64_t defaultsKey = runtime::win32FoundationStringConstant("contract-key");
    require(defaultsKey != 0, "NSUserDefaults key is represented by NSString");
    require(invokeObjc(defaults, "integerForKey:", defaultsKey) == 0,
            "NSUserDefaults missing integer defaults to zero");
    (void)invokeObjc(defaults, "setInteger:forKey:", 42, defaultsKey);
    require(invokeObjc(defaults, "integerForKey:", defaultsKey) == 42,
            "NSUserDefaults preserves integer values for the process");

    const uint64_t temporaryDirectory = invoke("_NSTemporaryDirectory", {});
    require(temporaryDirectory != 0, "NSTemporaryDirectory returns an NSString");
    const uint64_t temporaryUtf8 = invokeObjc(temporaryDirectory, "UTF8String");
    require(temporaryUtf8 != 0 &&
            std::string_view(reinterpret_cast<const char*>(temporaryUtf8)) == "/tmp/",
            "NSTemporaryDirectory uses Mosaic's guest /tmp namespace");
    (void)invokeObjc(defaults, "setObject:forKey:", temporaryDirectory, defaultsKey);
    require(invokeObjc(defaults, "objectForKey:", defaultsKey) == temporaryDirectory,
            "NSUserDefaults preserves object values for the process");
    require(invokeObjc(defaults, "synchronize") == 1,
            "NSUserDefaults synchronize reports success");
    (void)invokeObjc(defaults, "removeObjectForKey:", defaultsKey);
    require(invokeObjc(defaults, "objectForKey:", defaultsKey) == 0,
            "NSUserDefaults removes object values by key");

    const uint64_t searchPaths = invoke("_NSSearchPathForDirectoriesInDomains", {5, 1, 1});
    require(searchPaths != 0, "NSSearchPath returns an NSArray object");
    const uint64_t firstPath = invokeObjc(searchPaths, "firstObject");
    require(firstPath != 0, "NSArray firstObject returns an NSString");
    const uint64_t firstPathUtf8 = invokeObjc(firstPath, "UTF8String");
    require(firstPathUtf8 >= foundationData.stringArenaAddress &&
            firstPathUtf8 < foundationData.stringArenaAddress + foundationData.stringArenaSize,
            "NSString UTF8String points into guest-readable Foundation memory");
    require(std::string_view(reinterpret_cast<const char*>(firstPathUtf8)) == "/Users/mosaic/Library",
            "NSSearchPath exposes the canonical guest Library path");

    const uint64_t arrayValuesAddress = reinterpret_cast<uint64_t>(scratch.data() + 64);
    const std::array<uint64_t, 2> arrayValues{0x1111222233334444ULL,
                                               0x5555666677778888ULL};
    std::memcpy(scratch.data() + 64, arrayValues.data(), sizeof(arrayValues));
    const uint64_t createdArray = invoke(
        "_CFArrayCreate", {0, arrayValuesAddress, arrayValues.size(), 0});
    require(createdArray != 0, "CFArrayCreate returns a guest CFArray object");
    require(invoke("_CFArrayGetCount", {createdArray}) == arrayValues.size(),
            "CFArrayCreate preserves the requested element count");
    require(invoke("_CFArrayGetValueAtIndex", {createdArray, 0}) == arrayValues[0] &&
                invoke("_CFArrayGetValueAtIndex", {createdArray, 1}) == arrayValues[1],
            "CFArrayCreate copies guest references in order");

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
