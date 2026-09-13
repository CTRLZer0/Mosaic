// Mosaic — Win32 IOKit compatibility for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32IOKitProvider.h"

#if defined(_WIN32)

#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {
constexpr size_t kArenaSize = 64U * 1024U;
constexpr uint32_t kPlatformExpertService = 0x2101U;
constexpr uint32_t kOptionsEntry = 0x2102U;
struct State {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, kArenaSize> arena{};
    size_t offset = 0;
    uint64_t mainPortDefaultAddress = 0;
    std::unordered_map<uint64_t, std::string> matchingClasses;

    State() {
        mainPortDefaultAddress = allocate(sizeof(uint32_t), alignof(uint32_t));
    }

    uint64_t allocate(size_t size, size_t alignment = 8) {
        const size_t aligned = (offset + alignment - 1U) & ~(alignment - 1U);
        if (aligned > arena.size() || size > arena.size() - aligned) return 0;
        auto* pointer = arena.data() + aligned;
        std::memset(pointer, 0, size);
        offset = aligned + size;
        return reinterpret_cast<uint64_t>(pointer);
    }
};

State& state() {
    static State value;
    return value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}
core::Status bindServiceMatching(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        std::string className;
        auto status = readGuestCString(
            frame, frame.generalPurpose[0], className, "IOServiceMatching class");
        if (!status) return status;
        std::lock_guard lock(state().mutex);
        const uint64_t token = state().allocate(16, 8);
        if (token == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "IOKit matching arena exhausted");
        }
        state().matchingClasses.emplace(token, std::move(className));
        frame.generalPurpose[0] = token;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindGetMatchingService(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint64_t matching = frame.generalPurpose[1];
        std::string className;
        {
            std::lock_guard lock(state().mutex);
            const auto found = state().matchingClasses.find(matching);
            if (found != state().matchingClasses.end()) {
                className = found->second;
                state().matchingClasses.erase(found);
            }
        }
        frame.generalPurpose[0] =
            className == "IOPlatformExpertDevice" ? kPlatformExpertService : 0U;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindRegistryEntryFromPath(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        std::string path;
        auto status = readGuestCString(
            frame, frame.generalPurpose[1], path, "IORegistryEntryFromPath path");
        if (!status) return status;
        frame.generalPurpose[0] =
            path == "IODeviceTree:/options" ? kOptionsEntry : 0U;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindCreateProperty(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint32_t entry = static_cast<uint32_t>(frame.generalPurpose[0]);
        std::string key;
        if (!win32CoreFoundationStringValue(frame, frame.generalPurpose[1], key)) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "IOKit property key is not a CFString");
        }
        std::string value;
        if (entry == kPlatformExpertService && key == "IOPlatformUUID") {
            value = "00000000-0000-4000-8000-000000000001";
        } else if ((entry == kPlatformExpertService || entry == kOptionsEntry) &&
                   (key == "model" || key == "Model")) {
            value = "Mosaic Virtual Mac";
        }
        frame.generalPurpose[0] = value.empty()
            ? 0 : win32CoreFoundationCreateString(value, false);
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindObjectRelease(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint32_t object = static_cast<uint32_t>(frame.generalPurpose[0]);
        frame.generalPurpose[0] =
            (object == 0 || object == kPlatformExpertService || object == kOptionsEntry)
                ? 0U : 0xe00002c0U;
        return core::Status::ok();
    }, guestAddress);
}

}  // namespace

bool isWin32IOKitInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "IOKit" || base == "MI";
}
Win32IOKitProviderData win32IOKitProviderData() noexcept {
    auto& value = state();
    return {reinterpret_cast<uint64_t>(value.arena.data()), value.arena.size()};
}

core::Status bindWin32IOKitProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    const auto symbol = bareSymbol(symbolName);
    handled = true;
    if (symbol == "kIOMainPortDefault") {
        guestAddress = state().mainPortDefaultAddress;
        return core::Status::ok();
    }
    if (symbol == "IOServiceMatching")
        return bindServiceMatching(symbolName, bridge, guestAddress);
    if (symbol == "IOServiceGetMatchingService")
        return bindGetMatchingService(symbolName, bridge, guestAddress);
    if (symbol == "IORegistryEntryFromPath")
        return bindRegistryEntryFromPath(symbolName, bridge, guestAddress);
    if (symbol == "IORegistryEntryCreateCFProperty")
        return bindCreateProperty(symbolName, bridge, guestAddress);
    if (symbol == "IOObjectRelease")
        return bindObjectRelease(symbolName, bridge, guestAddress);
    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail
#endif
