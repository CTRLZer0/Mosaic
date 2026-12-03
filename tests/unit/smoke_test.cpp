#include <iostream>

#if defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/core/Log.h>
#if MOSAIC_ENABLE_EXPERIMENTAL_JIT
#include <mosaic/exec/DebugJITProvider.h>
#endif
#include <mosaic/exec/ExecutableMemory.h>
#include <mosaic/exec/ExecutionProvider.h>
#include <mosaic/exec/InterpreterProvider.h>
#include <mosaic/exec/JITActivationState.h>
#include <mosaic/exec/JITRequest.h>
#include <mosaic/exec/NativeJITProvider.h>
#include <mosaic/foundation/FoundationOverlay.h>
#include <mosaic/graphics/GraphicsBridge.h>
#include <mosaic/input/InputSubsystem.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/media/MediaPipeline.h>
#include <mosaic/nib/NibLoader.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/process/VirtualProcess.h>
#include <mosaic/routing/FrameworkRouter.h>
#include <mosaic/vfs/VirtualFileSystem.h>
#include <mosaic/xpc/XPCBridge.h>

#include "TestSupport.h"

int main() {
    using namespace mosaic;

    require(loader::hostArchitecture() == loader::Architecture::Arm64 ||
                loader::hostArchitecture() == loader::Architecture::Arm64e,
            "host architecture is supported");

    vfs::VirtualFileSystem fs;
    fs.mount("/Applications", "/private/var/containers/Bundle/Application");
    require(fs.classify("/Applications/Foo.app") == vfs::PathClass::HostBacked,
            "VFS mount resolves descendants");

    routing::FrameworkRouter router;
    router.addRoute("/System/Library/Frameworks/AppKit.framework",
                    {"/System/iOSSupport/System/Library/Frameworks/UIKit.framework", false});
    require(router.resolve("/System/Library/Frameworks/AppKit.framework").has_value(),
            "framework route resolves");

    router.addRoute("/System/Library/Frameworks/Foundation.framework/Foundation",
                    {"/System/Library/Frameworks/Foundation.framework/Foundation", true});
    require(router.resolve(
                "/System/Library/Frameworks/Foundation.framework/Versions/C/Foundation")
                .has_value(),
            "versioned macOS framework install names resolve canonically");

    objc::initializeRuntimeBridge();
    foundation::FoundationOverlay::apply();

    appkit::AppKitCompat compat;
    require(compat.mappingFor("NSWindow").has_value(), "AppKit class mapping resolves");
    require(compat.mappingFor("NSWindow")->iOSClass == "UIWindow",
            "AppKit default window mapping targets UIKit");
    require(static_cast<bool>(compat.initializeRuntime()),
            "AppKit compatibility runtime initializes");
    require(compat.symbolAddressFor("_NSApp").has_value(), "NSApp export resolves");
    require(compat.symbolAddressFor("_OBJC_CLASS_$_NSApplication").has_value(),
            "NSApplication export resolves");
    require(compat.symbolAddressFor("_OBJC_CLASS_$_NSWindow").has_value(),
            "NSWindow export resolves");
    require(compat.symbolAddressFor("_OBJC_CLASS_$_NSView").has_value(),
            "NSView export resolves");
    require(compat.symbolAddressFor("_OBJC_CLASS_$_NSTextField").has_value(),
            "NSTextField export resolves");
    require(compat.symbolAddressFor("_OBJC_CLASS_$_NSButton").has_value(),
            "NSButton export resolves");
    require(compat.presentationBackend() == appkit::PresentationBackend::Headless,
            "macOS tests select the headless window presenter");

#if defined(__APPLE__)
    struct GuestPoint {
        double x;
        double y;
    };
    struct GuestSize {
        double width;
        double height;
    };
    struct GuestRect {
        GuestPoint origin;
        GuestSize size;
    };
    using MessageId = id (*)(id, SEL);
    using MessageIdObject = id (*)(id, SEL, id);
    using InitializeWindow = id (*)(id, SEL, GuestRect, uint64_t, uint64_t, BOOL);
    using MessageVoidObject = void (*)(id, SEL, id);
    using MessageVoidRect = void (*)(id, SEL, GuestRect);
    Class compatibilityWindowClass = objc_getClass("NSWindow");
    id compatibilityWindow = reinterpret_cast<MessageId>(objc_msgSend)(
        reinterpret_cast<id>(compatibilityWindowClass), sel_registerName("alloc"));
    compatibilityWindow = reinterpret_cast<InitializeWindow>(objc_msgSend)(
        compatibilityWindow, sel_registerName("initWithContentRect:styleMask:backing:defer:"),
        GuestRect{{0, 0}, {480, 320}}, 0, 0, NO);
    reinterpret_cast<MessageVoidObject>(objc_msgSend)(
        compatibilityWindow, sel_registerName("makeKeyAndOrderFront:"), nil);
    require(compat.presentedWindowCount() == 1,
            "NSWindow presentation reaches the selected backend");
    id contentView = reinterpret_cast<MessageId>(objc_msgSend)(
        compatibilityWindow, sel_registerName("contentView"));
    require(contentView != nil, "NSWindow exposes a compatibility content view");
    Class textFieldClass = objc_getClass("NSTextField");
    id stringToken = class_createInstance(objc_getClass("NSObject"), 0);
    id textField = reinterpret_cast<MessageIdObject>(objc_msgSend)(
        reinterpret_cast<id>(textFieldClass), sel_registerName("labelWithString:"),
        stringToken);
    reinterpret_cast<MessageVoidRect>(objc_msgSend)(
        textField, sel_registerName("setFrame:"), GuestRect{{20, 30}, {240, 28}});
    reinterpret_cast<MessageVoidObject>(objc_msgSend)(
        contentView, sel_registerName("addSubview:"), textField);
    require(reinterpret_cast<MessageId>(objc_msgSend)(
                textField, sel_registerName("stringValue")) == stringToken,
            "NSTextField preserves its guest string value");
    require(compat.attachedViewCount() == 1,
            "NSView.addSubview reaches the selected backend");
#endif

    input::InputSubsystem input;
    input.postEvent({input::EventType::PointerDown, input::PointerType::Mouse, 10.0, 12.0});
    require(input.pendingEvents() == 1, "input event is queued");

    graphics::GraphicsBridge graphics;
    graphics.setPreferredBackend(graphics::Backend::NativeMetal);
    require(graphics.preferredBackend() == graphics::Backend::NativeMetal,
            "native Metal is the default graphics preference");
    require(graphics.supportsBackend(graphics::Backend::NativeMetal),
            "native Metal backend is supported");

    exec::InterpreterProvider interpreter;
    exec::ExecutionProvider& provider = interpreter;
    require(provider.isAvailable(), "interpreter provider is available");
    require(provider.enableForProcess(0), "interpreter provider accepts current process");
    require(!provider.capabilities().jitEnabled, "interpreter provider does not advertise JIT");
    exec::ExecutableMemory unauthorizedMemory;
    require(!static_cast<bool>(
                unauthorizedMemory.allocate(4096, provider.capabilities())),
            "executable memory rejects a provider without JIT capability");

#if MOSAIC_ENABLE_EXPERIMENTAL_JIT
    exec::DebugJITProvider debugJIT;
    require(!debugJIT.isAvailable(), "debug JIT remains unavailable before integration");

    bool debugActivationCalled = false;
    exec::DebugJITProvider configuredDebugJIT([&debugActivationCalled](pid_t targetPID) {
        debugActivationCalled = targetPID == 42;
        return debugActivationCalled;
    });
    require(configuredDebugJIT.isAvailable(), "configured debug JIT is available");
    require(configuredDebugJIT.prepare(), "configured debug JIT prepares");
    require(configuredDebugJIT.enableForProcess(42), "configured debug JIT activates");
    require(debugActivationCalled && configuredDebugJIT.capabilities().jitEnabled,
            "debug JIT reports executable memory only after activation");
#endif

    // Host-native executable memory remains a developer/test facility. It is
    // not registered by the shipping mobile runtime and is distinct from the
    // opt-in device-JIT feature above.
    exec::NativeJITProvider nativeJIT;
    require(nativeJIT.isAvailable(), "native execution is available on macOS");
    require(nativeJIT.prepare() && nativeJIT.enableForProcess(0),
            "native execution provider enables the current process");
    require(nativeJIT.capabilities().jitEnabled,
            "native execution provider authorizes host executable memory");

    require(exec::kMosaicJITProtocolVersion == 1, "JIT protocol version is stable");
    exec::MosaicJITRequest request;
    request.targetPID = 42;
    request.requestID = 1;
    require(request.protocolVersion == exec::kMosaicJITProtocolVersion,
            "JIT request initializes its protocol version");

    core::logMessage(core::LogLevel::Info, "smoke", "all module stubs linked and executed");
    std::cout << "mosaic smoke test passed" << std::endl;
    return 0;
}