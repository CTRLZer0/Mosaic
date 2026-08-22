#include <cassert>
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

int main() {
    using namespace mosaic;

    assert(loader::hostArchitecture() == loader::Architecture::Arm64 ||
           loader::hostArchitecture() == loader::Architecture::Arm64e);

    vfs::VirtualFileSystem fs;
    fs.mount("/Applications", "/private/var/containers/Bundle/Application");
    assert(fs.classify("/Applications/Foo.app") == vfs::PathClass::HostBacked);

    routing::FrameworkRouter router;
    router.addRoute("/System/Library/Frameworks/AppKit.framework",
                    {"/System/iOSSupport/System/Library/Frameworks/UIKit.framework", false});
    assert(router.resolve("/System/Library/Frameworks/AppKit.framework").has_value());

    objc::initializeRuntimeBridge();
    foundation::FoundationOverlay::apply();

    appkit::AppKitCompat compat;
    compat.registerMapping("NSWindow", "UIWindow");
    assert(compat.mappingFor("NSWindow").has_value());

    input::InputSubsystem input;
    input.postEvent({input::EventType::PointerDown, input::PointerType::Mouse, 10.0, 12.0});
    assert(input.pendingEvents() == 1);

    graphics::GraphicsBridge graphics;
    graphics.setPreferredBackend(graphics::Backend::NativeMetal);
    assert(graphics.supportsBackend(graphics::Backend::NativeMetal));

    exec::InterpreterProvider interpreter;
    exec::ExecutionProvider& provider = interpreter;
    assert(provider.isAvailable());
    assert(provider.enableForProcess(0));
    assert(!provider.capabilities().jitEnabled);

    exec::DebugJITProvider debugJIT;
    assert(!debugJIT.isAvailable());

    assert(exec::kMosaicJITProtocolVersion == 1);
    exec::MosaicJITRequest request;
    request.targetPID = 42;
    request.requestID = 1;
    assert(request.protocolVersion == exec::kMosaicJITProtocolVersion);

    core::logMessage(core::LogLevel::Info, "smoke", "all module stubs linked and executed");
    std::cout << "mosaic smoke test passed" << std::endl;
    return 0;
}
