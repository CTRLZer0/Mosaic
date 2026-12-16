// Mosaic — Win32 libobjc provider adapter contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32LibObjCProvider.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string_view>

#include <mosaic/appkit/AppKitCompat.h>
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

    std::cerr << "STAGE plain-association-start\\n";
    const auto plainHolder = reinterpret_cast<uint64_t>(
        objc::createWindowsHostObject(nsObject));
    const auto plainValue = reinterpret_cast<uint64_t>(
        objc::createWindowsHostObject(nsObject));
    require(plainHolder != 0 && plainValue != 0,
            "plain NSObject association fixtures allocate");
    require(objc::setWindowsAssociatedObject(
                plainHolder, 0x1234, plainValue, 0),
            "plain NSObject association delegates to libobjc2");
    std::cerr << "STAGE plain-association-done\\n";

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
    require(objc::selectorName(selector) == "answer",
            "interned selector resolves through the tracked registry");
    require(objc::selectorName(0x4141414141414141ULL).empty(),
            "untracked selector is rejected before libobjc2 name lookup");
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

    frame.generalPurpose[0] = dynamicClass;
    frame.generalPurpose[1] = 0x4141414141414141ULL;
    frame.generalPurpose[2] = kGuestImp;
    frame.generalPurpose[3] = kGuestBase + 64;
    status = bridge.dispatch(exec::AArch64HostCallBridge::kFirstService + 1, frame);
    require(!status && status.code == mosaic::core::StatusCode::InvalidArgument,
            "class_addMethod rejects a non-interned selector before libobjc2");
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

    std::cerr << "STAGE empty-cache\\n";
    const auto providerData = runtime::win32LibObjCProviderData();
    guestAddress = 0;
    handled = false;
    status = runtime::bindWin32LibObjCProviderCall(
        "__objc_empty_cache", bridge, appKit, guestAddress, handled);
    require(status && handled && guestAddress == providerData.address &&
                providerData.size >= 32,
            "Apple empty-cache metadata uses the mapped libobjc provider arena");
    std::array<uint8_t, 16> emptyCache{};
    require(std::memcmp(reinterpret_cast<const void*>(guestAddress),
                        emptyCache.data(), emptyCache.size()) == 0,
            "Apple empty-cache sentinel starts zeroed");

    uint32_t service = exec::AArch64HostCallBridge::kFirstService + 3;
    status = runtime::bindWin32LibObjCProviderCall(
        "_class_getSuperclass", bridge, appKit, guestAddress, handled);
    require(status && handled, "class_getSuperclass binds");
    frame.generalPurpose[0] = dynamicClass;
    status = bridge.dispatch(service++, frame);
    require(status && frame.generalPurpose[0] == reinterpret_cast<uint64_t>(nsObject),
            "class_getSuperclass delegates to libobjc2");

    status = runtime::bindWin32LibObjCProviderCall(
        "_object_getClass", bridge, appKit, guestAddress, handled);
    require(status && handled, "object_getClass binds");
    frame.generalPurpose[0] = object;
    status = bridge.dispatch(service++, frame);
    require(status && frame.generalPurpose[0] == dynamicClass,
            "object_getClass delegates to libobjc2 identity");

    status = runtime::bindWin32LibObjCProviderCall(
        "_object_getClassName", bridge, appKit, guestAddress, handled);
    require(status && handled, "object_getClassName binds");
    frame.generalPurpose[0] = object;
    status = bridge.dispatch(service++, frame);
    require(status && frame.generalPurpose[0] >= providerData.address &&
                frame.generalPurpose[0] < providerData.address + providerData.size &&
                std::strcmp(reinterpret_cast<const char*>(frame.generalPurpose[0]),
                            className) == 0,
            "object_getClassName returns guest-readable libobjc2 class name");

    status = runtime::bindWin32LibObjCProviderCall(
        "_objc_autoreleasePoolPush", bridge, appKit, guestAddress, handled);
    require(status && handled, "objc_autoreleasePoolPush binds");
    frame.generalPurpose.fill(0);
    status = bridge.dispatch(service++, frame);
    const uint64_t pool = frame.generalPurpose[0];
    require(status && pool != 0, "libobjc2 autorelease pool pushes");

    std::cerr << "STAGE autorelease\\n";
    uint64_t retained = 0;
    require(objc::retainWindowsHostObject(object, retained) && retained == object,
            "test object retains before autorelease");
    status = runtime::bindWin32LibObjCProviderCall(
        "_objc_autorelease", bridge, appKit, guestAddress, handled);
    require(status && handled, "objc_autorelease binds");
    frame.generalPurpose[0] = object;
    status = bridge.dispatch(service++, frame);
    require(status && frame.generalPurpose[0] == object,
            "objc_autorelease delegates to libobjc2");

    std::cerr << "STAGE association\\n";
    const auto associated = reinterpret_cast<uint64_t>(
        objc::createWindowsHostObject(reinterpret_cast<void*>(dynamicClass)));
    require(associated != 0, "associated-object value is tracked");
    std::cerr << "STAGE association-created\\n";
    status = runtime::bindWin32LibObjCProviderCall(
        "_objc_setAssociatedObject", bridge, appKit, guestAddress, handled);
    require(status && handled, "objc_setAssociatedObject binds");
    std::cerr << "STAGE association-bound\\n";
    frame.generalPurpose[0] = object;
    frame.generalPurpose[1] = kGuestBase + 96;
    frame.generalPurpose[2] = associated;
    frame.generalPurpose[3] = 0;
    status = bridge.dispatch(service++, frame);
    require(static_cast<bool>(status),
            "objc_setAssociatedObject delegates to libobjc2");

    status = runtime::bindWin32LibObjCProviderCall(
        "_objc_autoreleasePoolPop", bridge, appKit, guestAddress, handled);
    require(status && handled, "objc_autoreleasePoolPop binds");
    frame.generalPurpose[0] = pool;
    status = bridge.dispatch(service++, frame);
    require(static_cast<bool>(status), "libobjc2 autorelease pool pops");
    require(objc::releaseWindowsHostObject(object),
            "tracked object releases after pool pop");
    require(objc::releaseWindowsHostObject(associated),
            "associated test object releases");

    // Swift's runtime inspects the Objective-C class header directly through
    // pointers returned by objc_lookUpClass and OBJC_CLASS imports. Those
    // libobjc2 class objects live in host memory, so guest loads must observe
    // them read-only without adding them to the guest memory map.
    status = runtime::bindWin32LibObjCProviderCall(
        "_objc_lookUpClass", bridge, appKit, guestAddress, handled);
    require(status && handled && guestAddress != 0, "objc_lookUpClass binds");
    char lookupName[] = "NSObject";
    std::array<exec::AArch64GuestMemoryRegion, 1> lookupMemory{{
        {reinterpret_cast<uint64_t>(lookupName),
         reinterpret_cast<uint8_t*>(lookupName), sizeof(lookupName),
         exec::GuestMemoryAccess::Read},
    }};
    frame.memory = lookupMemory;
    frame.generalPurpose.fill(0);
    frame.generalPurpose[0] = reinterpret_cast<uint64_t>(lookupName);
    const uint32_t lookupService =
        exec::AArch64HostCallBridge::kFirstService +
        static_cast<uint32_t>(bridge.size() - 1);
    status = bridge.dispatch(lookupService, frame);
    require(status && frame.generalPurpose[0] ==
                          reinterpret_cast<uint64_t>(nsObject),
            "objc_lookUpClass returns the host NSObject class pointer");

    auto readableClassExecutor = exec::makeDynarmicAArch64GuestExecutor();
    require(readableClassExecutor != nullptr,
            "Dynarmic executor is available for the host class readability test");
    alignas(16) std::array<uint32_t, 2> readClassHeader{
        0x39408000U,  // ldrb w0, [x0, #0x20]
        0xD65F03C0U,  // ret
    };
    std::vector<exec::AArch64GuestMemoryRegion> classReadMemory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(readClassHeader.data()),
         reinterpret_cast<uint8_t*>(readClassHeader.data()),
         readClassHeader.size() * sizeof(uint32_t),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Execute},
    };
    exec::AArch64GuestCall classReadCall;
    classReadCall.entryPoint =
        reinterpret_cast<uint64_t>(readClassHeader.data());
    classReadCall.arguments[0] = reinterpret_cast<uint64_t>(nsObject);
    classReadCall.argumentCount = 1;
    classReadCall.serviceDispatcher = &bridge;
    exec::AArch64GuestCallResult classReadResult;
    status = readableClassExecutor->invoke(
        classReadCall, classReadMemory, classReadResult);
    require(status && classReadResult.x0 ==
                          reinterpret_cast<const uint8_t*>(nsObject)[0x20],
            "guest code can read the host libobjc2 class Swift-metadata flag");

    alignas(16) std::array<uint32_t, 2> writeClassHeader{
        0x39008001U,  // strb w1, [x0, #0x20]
        0xD65F03C0U,  // ret
    };
    classReadMemory[1] = {
        reinterpret_cast<uint64_t>(writeClassHeader.data()),
        reinterpret_cast<uint8_t*>(writeClassHeader.data()),
        writeClassHeader.size() * sizeof(uint32_t),
        exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Execute};
    classReadCall.entryPoint =
        reinterpret_cast<uint64_t>(writeClassHeader.data());
    classReadCall.arguments[1] = 0xFF;
    classReadCall.argumentCount = 2;
    classReadResult = {};
    status = readableClassExecutor->invoke(
        classReadCall, classReadMemory, classReadResult);
    require(!status &&
                reinterpret_cast<const uint8_t*>(nsObject)[0x20] != 0xFF,
            "guest code cannot write the host libobjc2 class header");

    frame.memory = memory;
    handled = true;
    guestAddress = 0;
    status = runtime::bindWin32LibObjCProviderCall(
        "_mosaic_not_libobjc", bridge, appKit, guestAddress, handled);
    require(status && !handled && guestAddress == 0,
            "unknown libobjc symbols remain fail-closed for the resolver");

    std::cout << "Win32 libobjc provider contracts passed\n";
    return 0;
}
