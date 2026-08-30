#pragma once

#include <mach/mach.h>
#include <xpc/xpc.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace mosaic::xpc {

enum class ServiceSource {
    None,
    LocalMachPort,
    HostLaunchd,
};

struct XPCBridgeConfig {
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
    // iOS/iPadOS do not expose the macOS launchd namespace to an application
    // sandbox. Treat the host namespace as an opt-in compatibility path.
    bool useHostLaunchd = false;
#else
    bool useHostLaunchd = true;
#endif
    bool logConnections = true;
    std::vector<std::string> serviceAllowlist;
    std::vector<std::string> serviceDenylist;
    std::unordered_map<std::string, std::string> serviceAliases;
};

struct ServiceInfo {
    std::string name;
    std::string resolvedName;
    mach_port_t port = MACH_PORT_NULL;
    ServiceSource source = ServiceSource::None;
    kern_return_t bootstrapStatus = KERN_SUCCESS;
    bool available = false;
    std::string error;
};

// Process-local bootstrap/XPC namespace presented to a macOS guest.
//
// Mosaic compatibility backends can publish Mach ports or anonymous XPC
// endpoints under the service names the guest expects. Aliases let a macOS
// service name target a Mosaic backend without requiring that name to exist in
// the iOS launchd namespace. Only unresolved services can fall back to host
// launchd, and that fallback is disabled by default on iOS/iPadOS.
class XPCBridge {
public:
    explicit XPCBridge(XPCBridgeConfig config = {});
    ~XPCBridge();

    XPCBridge(const XPCBridge&) = delete;
    XPCBridge& operator=(const XPCBridge&) = delete;
    XPCBridge(XPCBridge&&) = delete;
    XPCBridge& operator=(XPCBridge&&) = delete;

    ServiceInfo lookupMachService(const std::string& serviceName) const;
    bool isAllowed(const std::string& serviceName) const;
    std::optional<std::string> resolveName(const std::string& serviceName) const;

    // Mach ports are borrowed. The publisher owns the underlying right and
    // must keep it valid while the service is registered.
    void registerMachService(const std::string& serviceName, mach_port_t port);
    bool registerMachServiceIfAbsent(const std::string& serviceName, mach_port_t port);
    void unregisterMachService(const std::string& serviceName);
    std::optional<mach_port_t> localMachPort(const std::string& serviceName) const;

    // XPC endpoints/listeners are retained by the bridge until unregistered.
    bool registerXPCEndpoint(const std::string& serviceName, xpc_endpoint_t endpoint);
    bool publishXPCListener(const std::string& serviceName, xpc_connection_t listener);
    void unregisterXPCEndpoint(const std::string& serviceName);

    // Returns a retained endpoint. The caller must xpc_release() it.
    std::optional<xpc_endpoint_t> acquireXPCEndpoint(
        const std::string& serviceName) const;

    void registerAlias(const std::string& guestServiceName,
                       const std::string& targetServiceName);
    void unregisterAlias(const std::string& guestServiceName);

    void setHostFallback(bool enabled);
    bool hostFallbackEnabled() const;
    bool logConnections() const;

private:
    struct LocalXPCService {
        xpc_connection_t listener = nullptr;
        xpc_endpoint_t endpoint = nullptr;
    };

    bool isAllowedLocked(const std::string& serviceName) const;
    bool isDeniedLocked(const std::string& serviceName) const;
    bool resolveNameLocked(const std::string& serviceName,
                           std::string& resolvedName,
                           std::string& error) const;
    kern_return_t lookupHost(const std::string& serviceName,
                             mach_port_t& port) const;

    mutable std::mutex mutex_;
    XPCBridgeConfig config_;
    std::unordered_map<std::string, mach_port_t> localMachServices_;
    std::unordered_map<std::string, LocalXPCService> localXPCServices_;
};

}  // namespace mosaic::xpc
