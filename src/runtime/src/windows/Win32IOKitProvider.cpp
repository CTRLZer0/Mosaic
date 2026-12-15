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
#include <vector>

#include <mosaic/exec/AArch64HostCallBridge.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {
constexpr size_t kArenaSize = 64U * 1024U;
constexpr uint32_t kPlatformExpertService = 0x2101U;
constexpr uint32_t kOptionsEntry = 0x2102U;
constexpr uint32_t kFirstIteratorToken = 0x3000U;
constexpr uint32_t kIoReturnUnsupported = 0xe00002c7U;
constexpr uint32_t kIoReturnBadArgument = 0xe00002c0U;

struct State {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, kArenaSize> arena{};
    size_t offset = 0;
    uint64_t mainPortDefaultAddress = 0;
    uint32_t nextIteratorToken = kFirstIteratorToken;
    uint32_t nextAssertionId = 1;
    std::unordered_map<uint64_t, std::string> matchingClasses;
    std::unordered_map<uint32_t, std::vector<uint32_t>> iterators;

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

core::Status writeGuestValue(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    const void* data, size_t length, std::string_view label) {
    if (address == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   std::string(label) + " is null");
    }
    auto* out = writableGuestBytes(frame, address, length);
    if (out == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(label) +
                                       " is outside writable guest memory");
    }
    std::memcpy(out, data, length);
    return core::Status::ok();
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
        if (object == 0 || object == kPlatformExpertService ||
            object == kOptionsEntry) {
            frame.generalPurpose[0] = 0U;
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        if (state().iterators.erase(object) != 0) {
            frame.generalPurpose[0] = 0U;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = kIoReturnBadArgument;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindGetMatchingServices(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint64_t matching = frame.generalPurpose[1];
        const uint64_t iteratorOut = frame.generalPurpose[2];
        std::string className;
        {
            std::lock_guard lock(state().mutex);
            const auto found = state().matchingClasses.find(matching);
            if (found != state().matchingClasses.end()) {
                className = found->second;
                state().matchingClasses.erase(found);
            }
        }
        std::vector<uint32_t> services;
        if (className == "IOPlatformExpertDevice") {
            services.push_back(kPlatformExpertService);
        }
        uint32_t token = 0;
        if (iteratorOut != 0) {
            std::lock_guard lock(state().mutex);
            token = state().nextIteratorToken++;
            state().iterators.emplace(token, std::move(services));
            auto status = writeGuestValue(frame, iteratorOut, &token,
                                          sizeof(token),
                                          "IOServiceGetMatchingServices out");
            if (!status) return status;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindIteratorNext(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint32_t iterator = static_cast<uint32_t>(frame.generalPurpose[0]);
        std::lock_guard lock(state().mutex);
        const auto found = state().iterators.find(iterator);
        if (found == state().iterators.end() || found->second.empty()) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const uint32_t service = found->second.front();
        found->second.erase(found->second.begin());
        if (found->second.empty()) state().iterators.erase(found);
        frame.generalPurpose[0] = service;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindCreateProperties(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint64_t propertiesOut = frame.generalPurpose[1];
        const uint64_t emptyDictionary =
            win32CoreFoundationCreateDictionary(
                std::span<const std::pair<uint64_t, uint64_t>>{});
        auto status = writeGuestValue(frame, propertiesOut, &emptyDictionary,
                                      sizeof(emptyDictionary),
                                      "IORegistryEntryCreateCFProperties out");
        if (!status) return status;
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindGetChildIterator(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint64_t iteratorOut = frame.generalPurpose[2];
        if (iteratorOut != 0) {
            uint32_t token = 0;
            {
                std::lock_guard lock(state().mutex);
                token = state().nextIteratorToken++;
                state().iterators.emplace(token, std::vector<uint32_t>{});
            }
            auto status = writeGuestValue(frame, iteratorOut, &token,
                                          sizeof(token),
                                          "IORegistryEntryGetChildIterator out");
            if (!status) return status;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindSimpleGprResult(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, uint64_t result) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [result](auto& frame) {
        frame.generalPurpose[0] = result;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindGetEntryName(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint64_t buffer = frame.generalPurpose[1];
        auto status = writeGuestValue(frame, buffer, "IOService", 10,
                                      "IORegistryEntryGetName out");
        if (!status) return status;
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindGetRegistryEntryId(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        uint64_t id = frame.generalPurpose[0];
        const uint64_t out = frame.generalPurpose[1];
        if (out != 0) {
            auto status = writeGuestValue(frame, out, &id, sizeof(id),
                                          "IORegistryEntryGetRegistryEntryID out");
            if (!status) return status;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindCreateKextInfo(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        frame.generalPurpose[0] = win32CoreFoundationCreateDictionary(
            std::span<const std::pair<uint64_t, uint64_t>>{});
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindTimeRemaining(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        // kIOPSTimeRemainingUnlimited: the virtual machine is on AC power.
        const double seconds = -2.0;
        uint64_t bits = 0;
        std::memcpy(&bits, &seconds, sizeof(bits));
        frame.vectors[0][0] = bits;
        frame.vectors[0][1] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindPmAssertionCreate(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint64_t assertionOut = frame.generalPurpose[3];
        uint32_t id = 1;
        {
            std::lock_guard lock(state().mutex);
            id = state().nextAssertionId++;
        }
        if (assertionOut != 0) {
            auto status = writeGuestValue(frame, assertionOut, &id, sizeof(id),
                                          "IOPMAssertionCreateWithName out");
            if (!status) return status;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindPmDeclareUserActivity(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint64_t assertionOut = frame.generalPurpose[2];
        uint32_t id = 1;
        {
            std::lock_guard lock(state().mutex);
            id = state().nextAssertionId++;
        }
        if (assertionOut != 0) {
            auto status = writeGuestValue(frame, assertionOut, &id, sizeof(id),
                                          "IOPMAssertionDeclareUserActivity out");
            if (!status) return status;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindServiceOpen(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("IOKit", identity, bridge, [](auto& frame) {
        const uint64_t connectionOut = frame.generalPurpose[3];
        if (connectionOut != 0) {
            uint32_t zero = 0;
            (void)writeGuestValue(frame, connectionOut, &zero, sizeof(zero),
                                  "IOServiceOpen out");
        }
        frame.generalPurpose[0] = kIoReturnUnsupported;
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
    if (symbol == "kIOMainPortDefault" || symbol == "kIOMasterPortDefault") {
        guestAddress = state().mainPortDefaultAddress;
        return core::Status::ok();
    }
    if (symbol == "IOServiceMatching" || symbol == "IOServiceNameMatching")
        return bindServiceMatching(symbolName, bridge, guestAddress);
    if (symbol == "IOServiceGetMatchingService")
        return bindGetMatchingService(symbolName, bridge, guestAddress);
    if (symbol == "IOServiceGetMatchingServices")
        return bindGetMatchingServices(symbolName, bridge, guestAddress);
    if (symbol == "IOIteratorNext")
        return bindIteratorNext(symbolName, bridge, guestAddress);
    if (symbol == "IORegistryEntryFromPath")
        return bindRegistryEntryFromPath(symbolName, bridge, guestAddress);
    if (symbol == "IORegistryEntryCreateCFProperty")
        return bindCreateProperty(symbolName, bridge, guestAddress);
    if (symbol == "IORegistryEntryCreateCFProperties")
        return bindCreateProperties(symbolName, bridge, guestAddress);
    if (symbol == "IORegistryEntryGetChildIterator")
        return bindGetChildIterator(symbolName, bridge, guestAddress);
    if (symbol == "IORegistryEntryGetName" ||
        symbol == "IORegistryEntryGetNameInPlane" ||
        symbol == "_IOObjectGetClass" || symbol == "IOObjectGetClass") {
        return bindGetEntryName(symbolName, bridge, guestAddress);
    }
    if (symbol == "IORegistryEntryGetRegistryEntryID")
        return bindGetRegistryEntryId(symbolName, bridge, guestAddress);
    if (symbol == "IORegistryGetRootEntry")
        return bindSimpleGprResult(symbolName, bridge, guestAddress,
                                   kPlatformExpertService);
    if (symbol == "IORegistryEntryGetLocationInPlane") {
        return bindWin32ProviderCall("IOKit", symbolName, bridge,
            [](auto& frame) {
                const uint64_t locationOut = frame.generalPurpose[2];
                if (locationOut != 0) {
                    auto* out = writableGuestBytes(frame, locationOut, 1);
                    if (out != nullptr) out[0] = 0;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "OSKextCopyLoadedKextInfo")
        return bindCreateKextInfo(symbolName, bridge, guestAddress);
    if (symbol == "IOPSGetTimeRemainingEstimate")
        return bindTimeRemaining(symbolName, bridge, guestAddress);
    if (symbol == "IOPSGetPowerSourcesInfo" ||
        symbol == "IOPSCopyPowerSourcesInfo") {
        return bindWin32ProviderCall("IOKit", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = win32CoreFoundationCreateDictionary(
                    std::span<const std::pair<uint64_t, uint64_t>>{});
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "IOPSCopyPowerSourcesList") {
        return bindWin32ProviderCall("IOKit", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = win32CoreFoundationCreateArray(
                    std::span<const uint64_t>{});
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "IOPSGetPowerSourceDescription") {
        return bindWin32ProviderCall("IOKit", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "IOPMAssertionCreateWithName")
        return bindPmAssertionCreate(symbolName, bridge, guestAddress);
    if (symbol == "IOPMAssertionDeclareUserActivity")
        return bindPmDeclareUserActivity(symbolName, bridge, guestAddress);
    if (symbol == "IOPMAssertionRelease")
        return bindSimpleGprResult(symbolName, bridge, guestAddress, 0);
    if (symbol == "IOServiceOpen")
        return bindServiceOpen(symbolName, bridge, guestAddress);
    if (symbol == "IOServiceClose")
        return bindSimpleGprResult(symbolName, bridge, guestAddress, 0);
    if (symbol == "IOConnectCallStructMethod" ||
        symbol == "IOConnectCallScalarMethod") {
        return bindSimpleGprResult(symbolName, bridge, guestAddress,
                                   kIoReturnUnsupported);
    }
    if (symbol == "IORegistryEntryIDMatching") {
        return bindWin32ProviderCall("IOKit", symbolName, bridge,
            [](auto& frame) {
                std::lock_guard lock(state().mutex);
                const uint64_t token = state().allocate(16, 8);
                if (token == 0) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                state().matchingClasses.emplace(token, "IORegistryEntryID");
                frame.generalPurpose[0] = token;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "IOMasterPort") {
        return bindWin32ProviderCall("IOKit", symbolName, bridge,
            [](auto& frame) {
                const uint64_t out = frame.generalPurpose[1];
                if (out != 0) {
                    uint32_t zero = 0;
                    auto status = writeGuestValue(frame, out, &zero, sizeof(zero),
                                                  "IOMasterPort out");
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "IOObjectRelease")
        return bindObjectRelease(symbolName, bridge, guestAddress);
    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail
#endif
