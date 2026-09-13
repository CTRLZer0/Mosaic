// Mosaic — Win32 translated CGL provider behind M8.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32CGLProvider.h"

#if defined(_WIN32)
#include "Win32ProviderBridge.h"

#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/graphics/OpenGLFacade.h>

namespace mosaic::runtime::detail {
namespace {

constexpr uint32_t kCGLNoError = 0;
constexpr uint32_t kCGLBadAttribute = 10000;
constexpr uint32_t kCGLBadPixelFormat = 10002;
constexpr uint32_t kCGLBadContext = 10004;
constexpr uint32_t kCGLBadOffScreen = 10011;

constexpr char kErrorStrings[] =
    "no error\0bad attribute\0bad pixel format\0bad context\0bad offscreen\0";
constexpr size_t kNoErrorOffset = 0;
constexpr size_t kBadAttributeOffset = 9;
constexpr size_t kBadPixelFormatOffset = 23;
constexpr size_t kBadContextOffset = 40;
constexpr size_t kBadOffScreenOffset = 52;

struct PixelFormatState {};
struct ContextState {
    MOSAICDesktopOpenGLContext native = nullptr;
};
struct ProviderState {
    uint64_t nextHandle = 0x43474c0000000001ULL;
    std::mutex mutex;
    std::unordered_map<uint64_t, std::unique_ptr<PixelFormatState>> pixelFormats;
    std::unordered_map<uint64_t, std::unique_ptr<ContextState>> contexts;
};

ProviderState& state() {
    static auto* value = new ProviderState;
    return *value;
}

thread_local uint64_t currentContextHandle = 0;

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

uint64_t errorStringAddress(uint32_t error) {
    size_t offset = kBadAttributeOffset;
    switch (error) {
        case kCGLNoError: offset = kNoErrorOffset; break;
        case kCGLBadPixelFormat: offset = kBadPixelFormatOffset; break;
        case kCGLBadContext: offset = kBadContextOffset; break;
        case kCGLBadOffScreen: offset = kBadOffScreenOffset; break;
        default: break;
    }
    return reinterpret_cast<uint64_t>(kErrorStrings + offset);
}

uint8_t* writableGuestBytes(exec::AArch64GuestServiceCallFrame& frame,
                            uint64_t address, size_t size) {
    if (address == 0 || size == 0) return nullptr;
    for (const auto& region : frame.memory) {
        if (!exec::hasAccess(region.access, exec::GuestMemoryAccess::Write) ||
            address < region.guestBase) continue;
        const uint64_t offset = address - region.guestBase;
        if (offset <= region.size && size <= region.size - static_cast<size_t>(offset))
            return region.hostBase + static_cast<size_t>(offset);
    }
    return nullptr;
}
template <typename T>
bool writeGuest(exec::AArch64GuestServiceCallFrame& frame,
                uint64_t address, const T& value) {
    auto* bytes = writableGuestBytes(frame, address, sizeof(T));
    if (bytes == nullptr) return false;
    std::memcpy(bytes, &value, sizeof(T));
    return true;
}

bool supported(std::string_view symbol) {
    return symbol == "CGLChoosePixelFormat" ||
           symbol == "CGLCreateContext" ||
           symbol == "CGLDestroyContext" ||
           symbol == "CGLDestroyPixelFormat" ||
           symbol == "CGLErrorString" ||
           symbol == "CGLGetCurrentContext" ||
           symbol == "CGLGetVirtualScreen" ||
           symbol == "CGLSetCurrentContext" ||
           symbol == "CGLSetOffScreen";
}

uint64_t allocatePixelFormat() {
    auto& provider = state();
    std::lock_guard lock(provider.mutex);
    const uint64_t handle = provider.nextHandle++;
    provider.pixelFormats.emplace(handle, std::make_unique<PixelFormatState>());
    return handle;
}

}  // namespace
core::Status bindWin32CGLProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    const std::string symbol(bareSymbol(symbolName));
    if (!supported(symbol)) {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }
    handled = true;
    return bindWin32ProviderCall("M8-CGL", symbolName, bridge,
        [symbol](auto& frame) -> core::Status {
            if (symbol == "CGLChoosePixelFormat") {
                const uint64_t handle = allocatePixelFormat();
                if (!writeGuest(frame, frame.generalPurpose[1], handle) ||
                    !writeGuest<int32_t>(frame, frame.generalPurpose[2], 1)) {
                    frame.generalPurpose[0] = kCGLBadAttribute;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = kCGLNoError;
                return core::Status::ok();
            }
            if (symbol == "CGLDestroyPixelFormat") {
                auto& provider = state();
                std::lock_guard lock(provider.mutex);
                frame.generalPurpose[0] = provider.pixelFormats.erase(frame.generalPurpose[0])
                    ? kCGLNoError : kCGLBadPixelFormat;
                return core::Status::ok();
            }
            if (symbol == "CGLCreateContext") {
                const uint64_t pixelFormat = frame.generalPurpose[0];
                const uint64_t shareHandle = frame.generalPurpose[1];
                const uint64_t outputAddress = frame.generalPurpose[2];
                if (writableGuestBytes(frame, outputAddress, sizeof(uint64_t)) == nullptr) {
                    frame.generalPurpose[0] = kCGLBadAttribute;
                    return core::Status::ok();
                }
                MOSAICDesktopOpenGLContext sharedNative = nullptr;
                {
                    auto& provider = state();
                    std::lock_guard lock(provider.mutex);
                    if (!provider.pixelFormats.contains(pixelFormat)) {
                        frame.generalPurpose[0] = kCGLBadPixelFormat;
                        return core::Status::ok();
                    }
                    if (shareHandle != 0) {
                        const auto found = provider.contexts.find(shareHandle);
                        if (found == provider.contexts.end()) {
                            frame.generalPurpose[0] = kCGLBadContext;
                            return core::Status::ok();
                        }
                        sharedNative = found->second->native;
                    }
                }
                MOSAICDesktopOpenGLContext native = nullptr;
                if (!MOSAICOpenGLCreateDesktopContext(sharedNative, &native) || native == nullptr) {
                    frame.generalPurpose[0] = kCGLBadContext;
                    return core::Status::ok();
                }
                auto context = std::make_unique<ContextState>();
                context->native = native;
                uint64_t handle = 0;
                {
                    auto& provider = state();
                    std::lock_guard lock(provider.mutex);
                    handle = provider.nextHandle++;
                    provider.contexts.emplace(handle, std::move(context));
                }
                if (!writeGuest(frame, outputAddress, handle)) {
                    auto& provider = state();
                    std::lock_guard lock(provider.mutex);
                    provider.contexts.erase(handle);
                    MOSAICOpenGLDestroyDesktopContext(native);
                    frame.generalPurpose[0] = kCGLBadAttribute;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = kCGLNoError;
                return core::Status::ok();
            }
            if (symbol == "CGLDestroyContext") {
                const uint64_t handle = frame.generalPurpose[0];
                std::unique_ptr<ContextState> context;
                {
                    auto& provider = state();
                    std::lock_guard lock(provider.mutex);
                    const auto found = provider.contexts.find(handle);
                    if (found == provider.contexts.end()) {
                        frame.generalPurpose[0] = kCGLBadContext;
                        return core::Status::ok();
                    }
                    context = std::move(found->second);
                    provider.contexts.erase(found);
                }
                if (currentContextHandle == handle) {
                    (void)MOSAICOpenGLMakeDesktopContextCurrent(nullptr);
                    currentContextHandle = 0;
                }
                MOSAICOpenGLDestroyDesktopContext(context->native);
                frame.generalPurpose[0] = kCGLNoError;
                return core::Status::ok();
            }
            if (symbol == "CGLSetCurrentContext") {
                const uint64_t handle = frame.generalPurpose[0];
                if (handle == 0) {
                    frame.generalPurpose[0] = MOSAICOpenGLMakeDesktopContextCurrent(nullptr)
                        ? kCGLNoError : kCGLBadContext;
                    if (frame.generalPurpose[0] == kCGLNoError) currentContextHandle = 0;
                    return core::Status::ok();
                }
                MOSAICDesktopOpenGLContext native = nullptr;
                {
                    auto& provider = state();
                    std::lock_guard lock(provider.mutex);
                    const auto found = provider.contexts.find(handle);
                    if (found == provider.contexts.end()) {
                        frame.generalPurpose[0] = kCGLBadContext;
                        return core::Status::ok();
                    }
                    native = found->second->native;
                }
                if (!MOSAICOpenGLMakeDesktopContextCurrent(native)) {
                    frame.generalPurpose[0] = kCGLBadContext;
                    return core::Status::ok();
                }
                currentContextHandle = handle;
                frame.generalPurpose[0] = kCGLNoError;
                return core::Status::ok();
            }
            if (symbol == "CGLGetCurrentContext") {
                frame.generalPurpose[0] = currentContextHandle;
                return core::Status::ok();
            }
            if (symbol == "CGLGetVirtualScreen") {
                const uint64_t handle = frame.generalPurpose[0];
                {
                    auto& provider = state();
                    std::lock_guard lock(provider.mutex);
                    if (!provider.contexts.contains(handle)) {
                        frame.generalPurpose[0] = kCGLBadContext;
                        return core::Status::ok();
                    }
                }
                const int32_t screen = 0;
                if (!writeGuest(frame, frame.generalPurpose[1], screen)) {
                    frame.generalPurpose[0] = kCGLBadAttribute;
                    return core::Status::ok();
                }
                frame.generalPurpose[0] = kCGLNoError;
                return core::Status::ok();
            }
            if (symbol == "CGLSetOffScreen") {
                auto& provider = state();
                std::lock_guard lock(provider.mutex);
                frame.generalPurpose[0] = provider.contexts.contains(frame.generalPurpose[0])
                    ? kCGLBadOffScreen : kCGLBadContext;
                return core::Status::ok();
            }
            if (symbol == "CGLErrorString") {
                frame.generalPurpose[0] = errorStringAddress(
                    static_cast<uint32_t>(frame.generalPurpose[0]));
                return core::Status::ok();
            }
            frame.generalPurpose[0] = kCGLBadAttribute;
            return core::Status::ok();
        }, guestAddress);
}

Win32CGLProviderData win32CGLProviderData() {
    return {
        reinterpret_cast<uint64_t>(kErrorStrings),
        sizeof(kErrorStrings),
    };
}

}  // namespace mosaic::runtime::detail
#endif
