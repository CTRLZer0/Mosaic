// Mosaic — Win32 ImageIO provider for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32ImageIOProvider.h"

#if defined(_WIN32)
#include <array>
#include <mutex>
#include <string_view>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"

namespace mosaic::runtime::detail {
namespace {

constexpr std::array<std::pair<std::string_view, std::string_view>, 9> kConstants{{
    {"kCGImagePropertyPixelHeight", "PixelHeight"},
    {"kCGImagePropertyPixelWidth", "PixelWidth"},
    {"kCGImagePropertyDPIHeight", "DPIHeight"},
    {"kCGImagePropertyDPIWidth", "DPIWidth"},
    {"kCGImageDestinationLossyCompressionQuality",
     "kCGImageDestinationLossyCompressionQuality"},
    {"kCGImageSourceCreateThumbnailFromImageAlways",
     "kCGImageSourceCreateThumbnailFromImageAlways"},
    {"kCGImageSourceCreateThumbnailFromImageIfAbsent",
     "kCGImageSourceCreateThumbnailFromImageIfAbsent"},
    {"kCGImageSourceCreateThumbnailWithTransform",
     "kCGImageSourceCreateThumbnailWithTransform"},
    {"kCGImageSourceThumbnailMaxPixelSize",
     "kCGImageSourceThumbnailMaxPixelSize"},
}};

struct State {
    std::once_flag once;
    std::array<uint64_t, kConstants.size()> constantSlots{};
    bool ready = false;
};

State& state() {
    static State value;
    return value;
}
std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

core::Status ensureState() {
    auto& value = state();
    std::call_once(value.once, [&] {
        value.ready = true;
        for (size_t index = 0; index < kConstants.size(); ++index) {
            value.constantSlots[index] = win32CoreFoundationCreateString(
                kConstants[index].second, true);
            value.ready = value.ready && value.constantSlots[index] != 0;
        }
    });
    return value.ready ? core::Status::ok() :
        core::Status::error(core::StatusCode::ResourceExhausted,
                            "ImageIO constant allocation failed");
}

core::Status unsupportedCodecCall(std::string_view symbol) {
    return core::Status::error(
        core::StatusCode::Unsupported,
        "Win32 ImageIO codec backend is not implemented for " + std::string(symbol));
}

core::Status bindFunction(std::string_view symbolName,
                          exec::AArch64HostCallBridge& bridge,
                          uint64_t& guestAddress, bool& handled) {
    const auto symbol = bareSymbol(symbolName);
    const bool supported =
        symbol == "CGImageDestinationAddImage" ||
        symbol == "CGImageDestinationAddImageFromSource" ||
        symbol == "CGImageDestinationCreateWithData" ||
        symbol == "CGImageDestinationCreateWithDataConsumer" ||
        symbol == "CGImageDestinationCreateWithURL" ||
        symbol == "CGImageDestinationFinalize" ||
        symbol == "CGImageDestinationSetProperties" ||
        symbol == "CGImageSourceCopyPropertiesAtIndex" ||
        symbol == "CGImageSourceCreateImageAtIndex" ||
        symbol == "CGImageSourceCreateThumbnailAtIndex" ||
        symbol == "CGImageSourceCreateWithData" ||
        symbol == "CGImageSourceCreateWithURL" ||
        symbol == "CGImageSourceGetType";
    if (!supported) {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }
    handled = true;
    const std::string ownedSymbol(symbol);
    return bindWin32ProviderCall("ImageIO", symbolName, bridge,
        [ownedSymbol](auto&) {
            return unsupportedCodecCall(ownedSymbol);
        }, guestAddress);
}

}  // namespace

bool isWin32ImageIOInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "ImageIO";
}
Win32ImageIORuntimeData win32ImageIORuntimeData() noexcept {
    if (!ensureState()) return {};
    auto& value = state();
    return {reinterpret_cast<uint64_t>(value.constantSlots.data()),
            sizeof(value.constantSlots)};
}

core::Status resolveWin32ImageIOProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    guestAddress = 0;
    handled = false;
    auto status = ensureState();
    if (!status) return status;
    const auto symbol = bareSymbol(symbolName);
    for (size_t index = 0; index < kConstants.size(); ++index) {
        if (symbol == kConstants[index].first) {
            guestAddress = reinterpret_cast<uint64_t>(&state().constantSlots[index]);
            handled = true;
            return core::Status::ok();
        }
    }
    return core::Status::ok();
}
core::Status bindWin32ImageIOProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    auto status = resolveWin32ImageIOProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;
    return bindFunction(symbolName, bridge, guestAddress, handled);
}

}  // namespace mosaic::runtime::detail
#endif
