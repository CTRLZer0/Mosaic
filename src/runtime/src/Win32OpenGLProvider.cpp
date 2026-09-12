// Mosaic Ã¢â‚¬â€ Win32 translated M8/OpenGL provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32OpenGLProvider.h"

#if defined(_WIN32)
#include "Win32ProviderBridge.h"
#include "Win32OpenGLLegacyDispatch.h"

#include <array>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <memory>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/graphics/OpenGLFacade.h>

namespace mosaic::runtime::detail {
namespace {

constexpr size_t kArenaSize = 256U * 1024U;
constexpr size_t kMaximumGLString = 64U * 1024U;

struct PixelFormatState {};
struct ContextState {
    MOSAICDesktopOpenGLContext native = nullptr;
};

struct ProviderState {
    alignas(16) std::array<char, kArenaSize> arena{};
    size_t used = 0;
    uint64_t nextHandle = 0x4d38000000000001ULL;
    std::mutex mutex;
    std::unordered_map<std::string, uint64_t> strings;
    std::unordered_map<uint64_t, std::unique_ptr<PixelFormatState>> pixelFormats;
    std::unordered_map<uint64_t, std::unique_ptr<ContextState>> contexts;
};

thread_local uint64_t currentContextHandle = 0;
constexpr uint32_t kCGLNoError = 0;
constexpr uint32_t kCGLBadAttribute = 10000;
constexpr uint32_t kCGLBadPixelFormat = 10002;
constexpr uint32_t kCGLBadContext = 10004;

ProviderState& state() {
    static auto* value = new ProviderState;
    return *value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

uint64_t publishString(const unsigned char* source) {
    if (source == nullptr) return 0;
    size_t length = 0;
    while (length < kMaximumGLString && source[length] != 0) ++length;
    if (length == kMaximumGLString) return 0;

    std::string value(reinterpret_cast<const char*>(source), length);
    auto& provider = state();
    std::lock_guard lock(provider.mutex);
    if (const auto found = provider.strings.find(value); found != provider.strings.end()) {
        return found->second;
    }
    if (length + 1 > provider.arena.size() - provider.used) return 0;
    char* destination = provider.arena.data() + provider.used;
    std::memcpy(destination, value.data(), length);
    destination[length] = '\0';
    provider.used += length + 1;
    const uint64_t address = reinterpret_cast<uint64_t>(destination);
    provider.strings.emplace(std::move(value), address);
    return address;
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

bool supported(std::string_view symbol) {
    return symbol == "glGetString" || symbol == "glGetStringi" ||
           symbol == "glGetIntegerv" || symbol == "glGetError";
}

}  // namespace

bool isWin32OpenGLInstallName(std::string_view installName) {
    return installName == "@rpath/M8.framework/M8" ||
           installName == "M8" ||
           installName == "/System/Library/Frameworks/OpenGL.framework/OpenGL" ||
           installName == "/System/Library/Frameworks/OpenGL.framework/Versions/A/OpenGL";
}

core::Status bindWin32OpenGLProviderSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    const std::string symbol(bareSymbol(symbolName));
    if (!supported(symbol)) {
        return bindWin32OpenGLLegacySymbol(
            symbolName, bridge, guestAddress, handled);
    }
    handled = true;
    return bindWin32ProviderCall("M8", symbolName, bridge,
        [symbol](auto& frame) -> core::Status {
            if (symbol == "glGetString") {
                frame.generalPurpose[0] = publishString(
                    MOSAICOpenGLGetString(static_cast<uint32_t>(frame.generalPurpose[0])));
                return core::Status::ok();
            }
            if (symbol == "glGetStringi") {
                frame.generalPurpose[0] = publishString(MOSAICOpenGLGetStringi(
                    static_cast<uint32_t>(frame.generalPurpose[0]),
                    static_cast<uint32_t>(frame.generalPurpose[1])));
                return core::Status::ok();
            }
            if (symbol == "glGetIntegerv") {
                int32_t value = 0;
                if (!MOSAICOpenGLGetInteger(
                        static_cast<uint32_t>(frame.generalPurpose[0]), &value)) {
                    return core::Status::error(core::StatusCode::Unsupported,
                                               "M8 OpenGL integer query is unavailable");
                }
                auto* output = writableGuestBytes(frame, frame.generalPurpose[1], sizeof(value));
                if (output == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidArgument,
                                               "M8 glGetIntegerv output is not writable");
                }
                std::memcpy(output, &value, sizeof(value));
                return core::Status::ok();
            }
            frame.generalPurpose[0] = MOSAICOpenGLGetError();
            return core::Status::ok();
        }, guestAddress);
}

Win32OpenGLProviderData win32OpenGLProviderData() {
    auto& provider = state();
    return {reinterpret_cast<uint64_t>(provider.arena.data()), provider.arena.size()};
}

}  // namespace mosaic::runtime::detail
#endif
