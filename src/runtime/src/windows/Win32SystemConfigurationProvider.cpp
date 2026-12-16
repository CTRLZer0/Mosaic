// Mosaic — Win32 SystemConfiguration adapter for translated Darwin guests.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32SystemConfigurationProvider.h"
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <array>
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
constexpr uint32_t kReachable = 1U << 1;
constexpr uint32_t kIsLocalAddress = 1U << 16;
constexpr uint32_t kIsDirect = 1U << 17;
struct ReachabilityState {
    SOCKADDR_INET local{};
    SOCKADDR_INET remote{};
    bool hasLocal = false;
    bool hasRemote = false;
    uint64_t callback = 0;
    uint64_t callbackInfo = 0;
    uint64_t queue = 0;
};
std::mutex& stateMutex() { static std::mutex value; return value; }
std::unordered_map<uint64_t, ReachabilityState>& states() {
    static std::unordered_map<uint64_t, ReachabilityState> value;
    return value;
}
std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}
bool readDarwinSockaddr(const exec::AArch64GuestServiceCallFrame& frame,
                        uint64_t address, SOCKADDR_INET& out) {
    if (address == 0) return false;
    const auto* head = readableGuestBytes(frame, address, 2);
    if (head == nullptr) return false;
    const uint8_t length = head[0];
    const uint8_t family = head[1];
    if (family == AF_INET && length >= 16) {
        const auto* bytes = readableGuestBytes(frame, address, 16);
        if (bytes == nullptr) return false;
        out.si_family = AF_INET;
        std::memcpy(&out.Ipv4.sin_port, bytes + 2, 2);
        std::memcpy(&out.Ipv4.sin_addr, bytes + 4, 4);
        return true;
    }
    if (family == AF_INET6 && length >= 28) {
        const auto* bytes = readableGuestBytes(frame, address, 28);
        if (bytes == nullptr) return false;
        out.si_family = AF_INET6;
        std::memcpy(&out.Ipv6.sin6_port, bytes + 2, 2);
        std::memcpy(&out.Ipv6.sin6_flowinfo, bytes + 4, 4);
        std::memcpy(&out.Ipv6.sin6_addr, bytes + 8, 16);
        std::memcpy(&out.Ipv6.sin6_scope_id, bytes + 24, 4);
        return true;
    }
    return false;
}
uint32_t flagsFor(const ReachabilityState& state) {
    if (!state.hasRemote && !state.hasLocal) return 0;
    const SOCKADDR_INET* remote = state.hasRemote ? &state.remote : &state.local;
    MIB_IPFORWARD_ROW2 route{};
    SOCKADDR_INET bestSource{};
    const DWORD result = GetBestRoute2(nullptr, 0,
        state.hasLocal ? &state.local : nullptr, remote, 0, &route, &bestSource);
    if (result != NO_ERROR) return 0;
    uint32_t flags = kReachable;
    if (route.NextHop.si_family == AF_INET && route.NextHop.Ipv4.sin_addr.S_un.S_addr == 0)
        flags |= kIsDirect;
    else if (route.NextHop.si_family == AF_INET6 && IN6_IS_ADDR_UNSPECIFIED(&route.NextHop.Ipv6.sin6_addr))
        flags |= kIsDirect;
    if (state.hasLocal) flags |= kIsLocalAddress;
    return flags;
}
uint64_t createTarget(const exec::AArch64GuestServiceCallFrame& frame,
                      uint64_t localAddress, uint64_t remoteAddress) {
    ReachabilityState state;
    if (localAddress != 0) state.hasLocal = readDarwinSockaddr(frame, localAddress, state.local);
    if (remoteAddress != 0) state.hasRemote = readDarwinSockaddr(frame, remoteAddress, state.remote);
    if ((localAddress != 0 && !state.hasLocal) || (remoteAddress != 0 && !state.hasRemote)) return 0;
    const uint64_t token = win32CoreFoundationCreateOpaque();
    if (token == 0) return 0;
    std::lock_guard lock(stateMutex());
    states().emplace(token, state);
    return token;
}
core::Status bindFunction(std::string_view symbolName,
                          exec::AArch64HostCallBridge& bridge,
                          uint64_t& guestAddress, bool& handled) {
    const std::string symbol(bareSymbol(symbolName));
    const bool known = symbol == "SCNetworkReachabilityCreateWithAddress" ||
        symbol == "SCNetworkReachabilityCreateWithAddressPair" ||
        symbol == "SCNetworkReachabilityGetFlags" ||
        symbol == "SCNetworkReachabilitySetCallback" ||
        symbol == "SCNetworkReachabilitySetDispatchQueue" ||
        symbol == "SCNetworkInterfaceCopyAll" ||
        symbol == "SCNetworkInterfaceGetBSDName" ||
        symbol == "SCNetworkInterfaceGetLocalizedDisplayName";
    if (!known) { handled = false; guestAddress = 0; return core::Status::ok(); }
    handled = true;
    return bindWin32ProviderCall("SystemConfiguration", symbolName, bridge,
        [symbol](auto& frame) -> core::Status {
            if (symbol == "SCNetworkInterfaceCopyAll") {
                const std::array<uint64_t, 0> none{};
                frame.generalPurpose[0] = win32CoreFoundationCreateArray(none);
                return core::Status::ok();
            }
            if (symbol == "SCNetworkInterfaceGetBSDName" ||
                symbol == "SCNetworkInterfaceGetLocalizedDisplayName") {
                // No interface objects are produced by CopyAll above, so a
                // null interface handle has no name to report.
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (symbol == "SCNetworkReachabilityCreateWithAddress") {
                frame.generalPurpose[0] = createTarget(frame, 0, frame.generalPurpose[1]);
                return core::Status::ok();
            }
            if (symbol == "SCNetworkReachabilityCreateWithAddressPair") {
                frame.generalPurpose[0] = createTarget(frame, frame.generalPurpose[1], frame.generalPurpose[2]);
                return core::Status::ok();
            }
            const uint64_t target = frame.generalPurpose[0];
            std::lock_guard lock(stateMutex());
            auto found = states().find(target);
            if (found == states().end()) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
            if (symbol == "SCNetworkReachabilityGetFlags") {
                auto* output = writableGuestBytes(frame, frame.generalPurpose[1], sizeof(uint32_t));
                if (output == nullptr) { frame.generalPurpose[0] = 0; return core::Status::ok(); }
                const uint32_t flags = flagsFor(found->second);
                std::memcpy(output, &flags, sizeof(flags));
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (symbol == "SCNetworkReachabilitySetCallback") {
                found->second.callback = frame.generalPurpose[1];
                found->second.callbackInfo = 0;
                const uint64_t contextAddress = frame.generalPurpose[2];
                if (contextAddress != 0) {
                    const auto* context = readableGuestBytes(frame, contextAddress, 40);
                    if (context != nullptr) std::memcpy(&found->second.callbackInfo, context + 8, 8);
                }
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            found->second.queue = frame.generalPurpose[1];
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }, guestAddress);
}
}  // namespace
bool isWin32SystemConfigurationInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos ? installName : installName.substr(slash + 1);
    return base == "SystemConfiguration" || base == "SC";
}
core::Status bindWin32SystemConfigurationProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    return bindFunction(symbolName, bridge, guestAddress, handled);
}
}  // namespace mosaic::runtime::detail
#endif
