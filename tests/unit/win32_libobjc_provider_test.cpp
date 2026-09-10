// Mosaic — Win32 libobjc provider adapter contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibObjCProvider.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string_view>

#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

namespace {

void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}

}  // namespace
int main() {
    using mosaic::core::Status;
    namespace appkit = mosaic::appkit;
    namespace exec = mosaic::exec;
    namespace objc = mosaic::objc;
    namespace runtime = mosaic::runtime::detail;

    require(runtime::isWin32LibObjCInstallName("/usr/lib/libobjc.A.dylib"),
            "Darwin libobjc install name is recognized");
    require(!runtime::isWin32LibObjCInstallName(
                "/System/Library/Frameworks/Foundation.framework/Foundation"),
            "non-libobjc provider is rejected");

    appkit::AppKitCompat appKit;
    require(static_cast<bool>(appKit.initializeRuntime()),
            "AppKit initializes the shared libobjc2 host runtime");
    void* nsObject = objc::nativeClass("NSObject");
    require(nsObject != nullptr, "NSObject host class is available");

    exec::AArch64HostCallBridge bridge;
    std::array<uint8_t, 128> guestData{};
    constexpr uint64_t kGuestBase = 0x70000000ULL;
    constexpr uint64_t kGuestImp = 0x71000000ULL;
    constexpr char className[] = "MosaicDynamicObject";
    constexpr char types[] = "Q@:";
    std::memcpy(guestData.data(), className, sizeof(className));
    std::memcpy(guestData.data() + 64, types, sizeof(types));
    std::array<exec::AArch64GuestMemoryRegion, 1> memory{{
        {kGuestBase, guestData.data(), guestData.size(),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
    }};

    exec::AArch64GuestServiceCallFrame frame;
    frame.memory = memory;
    uint64_t guestAddress = 0;
    bool handled = false;
    Status status = runtime::bindWin32LibObjCProviderCall(
        "_OBJC_CLASS_$_NSObject", bridge, appKit, guestAddress, handled);
    require(status && handled && guestAddress == reinterpret_cast<uint64_t>(nsObject),
            "NSObject class import resolves to the shared libobjc2 class object");

    void* nsObjectMeta = objc::nativeMetaClass("NSObject");
    require(nsObjectMeta != nullptr, "NSObject libobjc2 metaclass is available");
    guestAddress = 0;
    handled = false;
    status = runtime::bindWin32LibObjCProviderCall(
        "_OBJC_METACLASS_$_NSObject", bridge, appKit, guestAddress, handled);
    require(status && handled && guestAddress == reinterpret_cast<uint64_t>(nsObjectMeta),
            "NSObject metaclass import resolves to the shared libobjc2 metaclass");

    guestAddress = 0;
    handled = false;
    status = runtime::bindWin32LibObjCProviderCall(
        "_objc_allocateClassPair", bridge, appKit, guestAddress, handled);
    require(status && handled && guestAddress != 0,
            "objc_allocateClassPair binds through libobjc provider");
    frame.generalPurpose[0] = reinterpret_cast<uint64_t>(nsObject);
    frame.generalPurpose[1] = kGuestBase;
    frame.generalPurpose[2] = 0;
    status = bridge.dispatch(exec::AArch64HostCallBridge::kFirstService, frame);
    require(status && frame.generalPurpose[0] != 0,
            "provider allocates a dynamic libobjc2 class");
    const uint64_t dynamicClass = frame.generalPurpose[0];
    require(objc::isWindowsHostSubclassOf(
                reinterpret_cast<void*>(dynamicClass), nsObject),
            "dynamic class preserves its Objective-C superclass");

    const uint64_t selector = objc::internSelector("answer");
    status = runtime::bindWin32LibObjCProviderCall(
        "_class_addMethod", bridge, appKit, guestAddress, handled);
    require(status && handled, "class_addMethod binds through libobjc provider");
    frame.generalPurpose[0] = dynamicClass;
    frame.generalPurpose[1] = selector;
    frame.generalPurpose[2] = kGuestImp;
    frame.generalPurpose[3] = kGuestBase + 64;
    status = bridge.dispatch(exec::AArch64HostCallBridge::kFirstService + 1, frame);
    require(status && frame.generalPurpose[0] == 1,
            "class_addMethod installs the guest method in libobjc2");
    status = runtime::bindWin32LibObjCProviderCall(
        "_objc_registerClassPair", bridge, appKit, guestAddress, handled);
    require(status && handled,
            "objc_registerClassPair binds through libobjc provider");
    frame.generalPurpose[0] = dynamicClass;
    status = bridge.dispatch(exec::AArch64HostCallBridge::kFirstService + 2, frame);
    require(static_cast<bool>(status),
            "dynamic libobjc2 class registers successfully");

    const auto object = reinterpret_cast<uint64_t>(
        objc::createWindowsHostObject(reinterpret_cast<void*>(dynamicClass)));
    require(object != 0, "dynamic class creates a tracked host object");
    const auto method = objc::resolveWindowsHostMethod(object, selector);
    require(method.has_value() && method->implementation == kGuestImp,
            "host method lookup preserves the guest ARM64 IMP");
    require(method->typeEncoding == types,
            "host method lookup preserves the Objective-C type encoding");
    handled = true;
    guestAddress = 0;
    status = runtime::bindWin32LibObjCProviderCall(
        "_mosaic_not_libobjc", bridge, appKit, guestAddress, handled);
    require(status && !handled && guestAddress == 0,
            "unknown libobjc symbols remain fail-closed for the resolver");

    std::cout << "Win32 libobjc provider contracts passed\n";
    return 0;
}
