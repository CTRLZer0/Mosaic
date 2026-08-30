/*
 * Mosaic — virtual bootstrap/XPC service broker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <mach/mach.h>
#include <xpc/xpc.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <mosaic/xpc/ServiceTransport.h>

namespace mosaic::xpc {

enum class ServiceSource { None, LocalMachPort, HostLaunchd };

enum class ServiceFailure {
    None,
    PolicyDenied,
    InvalidAlias,
    AliasCycle,
    NotFound,
    TransportError,
};

struct ServiceBrokerConfig {
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
    bool useHostLaunchd = false;
#else
    bool useHostLaunchd = true;
#endif
    bool logConnections = true;
    std::vector<std::string> serviceAllowlist;
    std::vector<std::string> serviceDenylist;
    std::unordered_map<std::string, std::string> serviceAliases;
    std::shared_ptr<const ServiceTransport> hostTransport;
};

struct ServiceInfo {
    std::string name;
    std::string resolvedName;
    mach_port_t port = MACH_PORT_NULL;
    ServiceSource source = ServiceSource::None;
    ServiceFailure failure = ServiceFailure::None;
    kern_return_t bootstrapStatus = KERN_SUCCESS;
    bool available = false;
    std::string error;
};

class ServiceBroker {
public:
    explicit ServiceBroker(ServiceBrokerConfig config = {});
    ~ServiceBroker();

    ServiceBroker(const ServiceBroker&) = delete;
    ServiceBroker& operator=(const ServiceBroker&) = delete;
    ServiceBroker(ServiceBroker&&) = delete;
    ServiceBroker& operator=(ServiceBroker&&) = delete;

    ServiceInfo lookupMachService(const std::string& serviceName) const;
    kern_return_t copyMachServiceSendRight(const std::string& serviceName,
                                           mach_port_t& servicePort) const;

    bool isAllowed(const std::string& serviceName) const;
    std::optional<std::string> resolveName(const std::string& serviceName) const;

    void registerMachService(const std::string& serviceName, mach_port_t port);
    bool registerMachServiceIfAbsent(const std::string& serviceName,
                                     mach_port_t port);
    void unregisterMachService(const std::string& serviceName);
    std::optional<mach_port_t> localMachPort(const std::string& serviceName) const;

    bool registerXPCEndpoint(const std::string& serviceName,
                             xpc_endpoint_t endpoint);
    bool publishXPCListener(const std::string& serviceName,
                            xpc_connection_t listener);
    void unregisterXPCEndpoint(const std::string& serviceName);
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
                           ServiceFailure& failure,
                           std::string& error) const;

    mutable std::mutex mutex_;
    ServiceBrokerConfig config_;
    std::shared_ptr<const ServiceTransport> hostTransport_;
    std::unordered_map<std::string, mach_port_t> localMachServices_;
    std::unordered_map<std::string, LocalXPCService> localXPCServices_;
};

}  // namespace mosaic::xpc
