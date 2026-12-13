// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32FoundationRuntime.h"
#include "windows/Win32UniformTypeIdentifiersProvider.h"

#include <array>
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
    namespace runtime = mosaic::runtime::detail;
    namespace objc = mosaic::objc;
    require(runtime::isWin32UniformTypeIdentifiersInstallName(
                "/System/Library/Frameworks/UniformTypeIdentifiers.framework/Versions/A/UniformTypeIdentifiers"),
            "UniformTypeIdentifiers install name is recognized");

    uint64_t classAddress = 0;
    bool handled = false;
    auto status = runtime::resolveWin32UniformTypeIdentifiersSymbol(
        "_OBJC_CLASS_$_UTType", classAddress, handled);
    require(status && handled && classAddress != 0,
            "UTType class resolves through the Win32 provider");
    require(classAddress == reinterpret_cast<uint64_t>(objc::nativeClass("UTType")),
            "UTType class identity is owned by libobjc2");

    uint64_t bundleSlot = 0;
    handled = false;
    status = runtime::resolveWin32UniformTypeIdentifiersSymbol(
        "_UTTypeBundle", bundleSlot, handled);
    require(status && handled && bundleSlot != 0,
            "UTTypeBundle global resolves as guest data");
    uint64_t bundleObject = 0;
    std::memcpy(&bundleObject, reinterpret_cast<void*>(bundleSlot), sizeof(bundleObject));
    require(bundleObject != 0, "UTTypeBundle contains a libobjc2 object");
    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");

    const auto foundationData = runtime::win32FoundationRuntimeData();
    const auto utiData = runtime::win32UniformTypeIdentifiersRuntimeData();
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {foundationData.stringArenaAddress,
         reinterpret_cast<uint8_t*>(foundationData.stringArenaAddress),
         foundationData.stringArenaSize,
         mosaic::exec::GuestMemoryAccess::Read},
        {utiData.address, reinterpret_cast<uint8_t*>(utiData.address), utiData.size,
         mosaic::exec::GuestMemoryAccess::Read}};

    uint64_t objcMessageEntry = 0;
    const auto objcMessageABI = mosaic::exec::darwinBridgeABIForSymbol("_objc_msgSend");
    status = bridge.bindTailCall("uti-contract-objc_msgSend", objcMessageABI,
        [](auto& frame) {
            bool messageHandled = false;
            auto messageStatus =
                runtime::dispatchWin32UniformTypeIdentifiersMessage(frame, messageHandled);
            if (!messageStatus) return messageStatus;
            if (!messageHandled) {
                return mosaic::core::Status::error(
                    mosaic::core::StatusCode::Unsupported,
                    "UTI contract message was not handled");
            }
            frame.scratch16 = frame.linkRegister;
            return mosaic::core::Status::ok();
        }, objcMessageEntry);
    require(status && objcMessageEntry != 0,
            "UTI objc_msgSend contract binds");

    auto invokeObjc = [&](uint64_t receiver, std::string_view selector,
                          uint64_t argument = 0) {
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = objcMessageEntry;
        call.arguments[0] = receiver;
        call.arguments[1] = objc::internSelector(selector);
        call.arguments[2] = argument;
        call.argumentCount = 3;
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        const auto invokeStatus = executor->invoke(call, memory, result);
        if (!invokeStatus) {
            std::cerr << "UTI objc_msgSend failed: " << invokeStatus.message << '\n';
        }
        require(static_cast<bool>(invokeStatus),
                "UTI objc_msgSend executes through Dynarmic");
        return result.x0;
    };

    const uint64_t appExtension = runtime::win32FoundationStringConstant("app");
    const uint64_t textExtension = runtime::win32FoundationStringConstant("txt");
    require(appExtension != 0 && textExtension != 0,
            "Foundation creates NSString arguments for UTI");

    const uint64_t appType = invokeObjc(
        classAddress, "typeWithFilenameExtension:", appExtension);
    const uint64_t textType = invokeObjc(
        classAddress, "typeWithFilenameExtension:", textExtension);
    require(appType != 0 && textType != 0,
            "UTType creates types from filename extensions");
    require(invokeObjc(appType, "conformsToType:", bundleObject) == 1,
            "application UTI conforms to UTTypeBundle");
    require(invokeObjc(textType, "conformsToType:", bundleObject) == 0,
            "text UTI does not conform to UTTypeBundle");

    const uint64_t identifier = invokeObjc(appType, "identifier");
    require(identifier != 0, "UTType exposes an identifier NSString");
    std::string identifierText;
    mosaic::exec::AArch64GuestServiceCallFrame stringFrame;
    stringFrame.memory = memory;
    require(runtime::win32FoundationStringValue(
                stringFrame, identifier, identifierText) &&
            identifierText == "com.apple.application-bundle",
            "UTType application identifier is canonical");

    uint64_t rtfSlot = 0;
    handled = false;
    status = runtime::resolveWin32UniformTypeIdentifiersSymbol(
        "_UTTypeRTF", rtfSlot, handled);
    require(status && handled && rtfSlot != 0,
            "UTTypeRTF global resolves as guest data");
    uint64_t rtfObject = 0;
    std::memcpy(&rtfObject, reinterpret_cast<void*>(rtfSlot), sizeof(rtfObject));
    require(rtfObject != 0, "UTTypeRTF contains a libobjc2 object");
    const uint64_t rtfIdentifier = invokeObjc(rtfObject, "identifier");
    require(rtfIdentifier != 0, "UTTypeRTF exposes an identifier NSString");
    stringFrame.memory = memory;
    require(runtime::win32FoundationStringValue(
                stringFrame, rtfIdentifier, identifierText) &&
            identifierText == "public.rtf",
            "UTTypeRTF identifier is public.rtf");
    const uint64_t rtfExtension = invokeObjc(rtfObject, "preferredFilenameExtension");
    require(rtfExtension != 0, "UTTypeRTF exposes a filename extension");
    stringFrame.memory = memory;
    require(runtime::win32FoundationStringValue(
                stringFrame, rtfExtension, identifierText) &&
            identifierText == "rtf",
            "UTTypeRTF extension is rtf");

    std::cout << "Win32 UniformTypeIdentifiers provider contracts passed\n";
    return 0;
}
