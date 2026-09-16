// Mosaic — Win32 M8/OpenGL provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32OpenGLProvider.h"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string_view>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/graphics/OpenGLFacade.h>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
}  // namespace

int main() {
    namespace runtime = mosaic::runtime::detail;
    require(runtime::isWin32OpenGLInstallName("@rpath/M8.framework/M8"),
            "M8 is recognized as the OpenGL compatibility provider");
    require(runtime::isWin32OpenGLInstallName(
                "/System/Library/Frameworks/OpenGL.framework/OpenGL"),
            "Darwin OpenGL install name is recognized");

    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");

    MOSAICDesktopOpenGLContext context = nullptr;
    require(MOSAICOpenGLCreateDesktopContext(nullptr, &context) && context != nullptr,
            "desktop OpenGL context is created");
    require(MOSAICOpenGLMakeDesktopContextCurrent(context),
            "desktop OpenGL context becomes current");

    std::array<uint8_t, 4096> scratch{};
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(), scratch.size(),
         mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write}};

    auto invokeTypedStatus = [&](std::string_view symbol, std::array<uint64_t, 8> args,
                                 std::array<mosaic::exec::AArch64GuestVector, 8> vectors,
                                 size_t vectorCount, uint64_t stackPointer, uint64_t& x0) {
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32OpenGLProviderSymbol(
            symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "M8 symbol binds");
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.vectorArguments = vectors;
        call.vectorArgumentCount = vectorCount;
        call.stackPointer = stackPointer;
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        x0 = result.x0;
        return status;
    };
    auto invokeTyped = [&](std::string_view symbol, std::array<uint64_t, 8> args,
                           std::array<mosaic::exec::AArch64GuestVector, 8> vectors,
                           size_t vectorCount, uint64_t stackPointer) {
        uint64_t x0 = 0;
        const auto status = invokeTypedStatus(symbol, args, vectors, vectorCount, stackPointer, x0);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "M8 trampoline executes");
        return x0;
    };
    auto invoke = [&](std::string_view symbol, std::array<uint64_t, 8> args) {
        return invokeTyped(symbol, args, {}, 0, 0);
    };

    (void)invoke("_glGetError", {});

    auto fp32 = [](float value) {
        mosaic::exec::AArch64GuestVector reg{};
        std::memcpy(&reg[0], &value, sizeof(value));
        return reg;
    };
    std::array<mosaic::exec::AArch64GuestVector, 8> fpArgs{};
    fpArgs[0] = fp32(0.0F);
    (void)invokeTyped("_glAccum", {0x0100U}, fpArgs, 1, 0);

    fpArgs = {};
    fpArgs[0] = fp32(0.1F); fpArgs[1] = fp32(0.2F);
    fpArgs[2] = fp32(0.3F); fpArgs[3] = fp32(1.0F);
    (void)invokeTyped("_glClearColor", {}, fpArgs, 4, 0);

    const uint64_t textureOut = reinterpret_cast<uint64_t>(scratch.data() + 128);
    (void)invoke("_glGenTextures", {1, textureOut});
    uint32_t texture = 0;
    std::memcpy(&texture, scratch.data() + 128, sizeof(texture));
    require(texture != 0, "legacy GL output pointer is translated into guest memory");

    uint64_t nullPixels = 0;
    std::memcpy(scratch.data(), &nullPixels, sizeof(nullPixels));
    (void)invokeTyped("_glTexImage2D",
                      {0x0DE1U, 0, 0x1908U, 1, 1, 0, 0x1908U, 0x1401U},
                      {}, 0, reinterpret_cast<uint64_t>(scratch.data()));
    (void)invoke("_glDeleteTextures", {1, textureOut});

    const uint64_t oneByte = reinterpret_cast<uint64_t>(scratch.data() + scratch.size() - 1);
    uint64_t ignoredResult = 0;
    auto rejected = invokeTypedStatus("_glColor3fv", {oneByte}, {}, 0, 0, ignoredResult);
    require(!rejected && rejected.code == mosaic::core::StatusCode::InvalidArgument,
            "legacy GL rejects a fixed-size vector that exceeds guest memory");

    const uint64_t oneTextureSlot = reinterpret_cast<uint64_t>(scratch.data() + scratch.size() - 4);
    rejected = invokeTypedStatus("_glGenTextures", {2, oneTextureSlot}, {}, 0, 0, ignoredResult);
    require(!rejected && rejected.code == mosaic::core::StatusCode::InvalidArgument,
            "legacy GL rejects counted output that exceeds guest memory");

    const uint64_t textureStack = reinterpret_cast<uint64_t>(scratch.data() + 256);
    std::memcpy(scratch.data() + 256, &oneByte, sizeof(oneByte));
    rejected = invokeTypedStatus("_glTexImage2D",
        {0x0DE1U, 0, 0x1908U, 1, 1, 0, 0x1908U, 0x1401U},
        {}, 0, textureStack, ignoredResult);
    require(!rejected && rejected.code == mosaic::core::StatusCode::InvalidArgument,
            "legacy GL validates full texture payload rather than one pointer byte");

    rejected = invokeTypedStatus("_glVertexPointer",
        {3, 0x1406U, 0, oneTextureSlot}, {}, 0, 0, ignoredResult);
    require(!rejected && rejected.code == mosaic::core::StatusCode::InvalidArgument,
            "legacy GL validates one complete client-array element at setup");

    rejected = invokeTypedStatus("_glPixelStorei",
        {0x0CF2U, 8}, {}, 0, 0, ignoredResult);
    require(!rejected && rejected.code == mosaic::core::StatusCode::Unsupported,
            "legacy GL fails closed on unmodelled unpack row length");

    const auto data = runtime::win32OpenGLProviderData();
    require(data.arenaAddress != 0 && data.arenaSize >= 4096,
            "M8 exposes a stable guest-visible return arena");

    uint64_t unknown = 0;
    bool handled = true;
    auto status = runtime::bindWin32OpenGLProviderSymbol(
        "_DefinitelyMissingOpenGLSymbol", bridge, unknown, handled);
    require(status && !handled && unknown == 0,
            "unknown M8 symbols remain fail-closed");

    require(MOSAICOpenGLMakeDesktopContextCurrent(nullptr),
            "desktop OpenGL context clears cleanly");
    MOSAICOpenGLDestroyDesktopContext(context);

    std::cout << "Win32 M8/OpenGL provider contracts passed\n";
    return 0;
}
