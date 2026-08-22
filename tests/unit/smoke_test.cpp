#include <iostream>

#include <mosaic/appkit/AppKitCompat.h>
#include <mosaic/core/Log.h>
#include <mosaic/exec/DebugJITProvider.h>
#include <mosaic/exec/ExecutionProvider.h>
#include <mosaic/exec/InterpreterProvider.h>
#include <mosaic/exec/JITActivationState.h>
#include <mosaic/exec/JITRequest.h>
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
    compat.registerMapping("NSWindow", "UIWindow");
    require(compat.mappingFor("NSWindow").has_value(), "AppKit class mapping resolves");
    require(static_cast<bool>(compat.initializeRuntime()),
            "AppKit compatibility runtime initializes");
    require(compat.symbolAddressFor("_NSApp").has_value(), "NSApp export resolves");
    require(compat.symbolAddressFor("_OBJC_CLASS_$_NSApplication").has_value(),
            "NSApplication export resolves");
    require(compat.symbolAddressFor("_OBJC_CLASS_$_NSWindow").has_value(),
            "NSWindow export resolves");

    input::InputSubsystem input;
    input.postEvent({input::EventType::PointerDown, input::PointerType::Mouse, 10.0, 12.0});
    require(input.pendingEvents() == 1, "input event is queued");

    graphics::GraphicsBridge graphics;
    graphics.setPreferredBackend(graphics::Backend::NativeMetal);
    require(graphics.supportsBackend(graphics::Backend::NativeMetal),
            "native Metal backend is supported");

    exec::InterpreterProvider interpreter;
    exec::ExecutionProvider& provider = interpreter;
    require(provider.isAvailable(), "interpreter provider is available");
    require(provider.enableForProcess(0), "interpreter provider accepts current process");
    require(!provider.capabilities().jitEnabled, "interpreter provider does not advertise JIT");

    exec::DebugJITProvider debugJIT;
    require(!debugJIT.isAvailable(), "debug JIT remains unavailable before integration");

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
