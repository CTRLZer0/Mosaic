/*
 * Mosaic — virtual bootstrap/XPC service broker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: process-local service namespace, ownership and policy boundary.
 * Changelog:
 * - 2026-08-30: add atomic compatibility-contract policy layer and per-service host gates.
 * - 2026-08-30: harden Mach/XPC ownership and alias policy.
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
#include <unordered_set>
#include <vector>

#include <mosaic/xpc/ServiceTransport.h>

namespace mosaic::xpc {

enum class ServiceSource { None, LocalMachPort, HostTransport };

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
    // Connection logging is deliberately opt-in: service lookup is a hot path
    // for some Cocoa stacks and synchronous stderr traffic is expensive on device.
    bool logConnections = false;
    std::vector<std::string> serviceAllowlist;
    std::vector<std::string> serviceDenylist;
    std::unordered_map<std::string, std::string> serviceAliases;
    std::shared_ptr<const ServiceTransport> hostTransport;
};

/// Runtime-neutral policy materialized from reviewed compatibility contracts.
/// Keeping this type in xpc avoids a dependency from the IPC hot path back into
/// the Compatibility Engine. A policy replacement is atomic under the broker lock.
struct ServicePolicyLayer {
    std::unordered_map<std::string, std::string> aliases;
    std::unordered_set<std::string> deniedServices;
    std::unordered_set<std::string> hostServices;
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

    /// Resolve a Mach service and return one send-right reference owned by the
    /// caller in ServiceInfo::port when available is true. The caller must
    /// eventually release that reference with mach_port_deallocate().
    ServiceInfo lookupMachService(const std::string& serviceName) const;

    /// bootstrap_look_up-compatible convenience wrapper. On success the
    /// returned servicePort is owned by the caller.
    kern_return_t copyMachServiceSendRight(const std::string& serviceName,
                                           mach_port_t& servicePort) const;

    bool isAllowed(const std::string& serviceName) const;
    std::optional<std::string> resolveName(const std::string& serviceName) const;

    /// Returns true only when the requested service resolves successfully and
    /// either baseline host fallback is enabled or the contract policy grants
    /// host access to that exact resolved name.
    bool hostLookupAllowed(const std::string& serviceName) const;

    /// Replace only the compatibility-generated layer. Baseline application
    /// policy, explicit aliases and published local services remain untouched.
    bool replaceContractPolicy(ServicePolicyLayer policy,
                               std::string* error = nullptr);
    void clearContractPolicy();

    /// Publish a task-local Mach service. The broker retains one send-right
    /// reference for the registration lifetime; the publisher keeps ownership
    /// of its original receive/send rights.
    bool registerMachService(const std::string& serviceName, mach_port_t port);
    bool registerMachServiceIfAbsent(const std::string& serviceName,
                                     mach_port_t port);
    void unregisterMachService(const std::string& serviceName);

    /// Register an endpoint by retaining it for the registration lifetime.
    bool registerXPCEndpoint(const std::string& serviceName,
                             xpc_endpoint_t endpoint);
    bool publishXPCListener(const std::string& serviceName,
                            xpc_connection_t listener);
    void unregisterXPCEndpoint(const std::string& serviceName);

    /// Returns a retained endpoint. The caller must xpc_release() it.
    std::optional<xpc_endpoint_t> copyXPCEndpoint(
        const std::string& serviceName) const;

    /// Manual aliases are baseline routing policy. Contract aliases live in a
    /// separate replaceable layer and take precedence over these entries.
    bool registerAlias(const std::string& guestServiceName,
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
    bool hostLookupAllowedLocked(const std::string& resolvedName) const;
    bool resolveNameLocked(const std::string& serviceName,
                           std::string& resolvedName,
                           ServiceFailure& failure,
                           std::string& error) const;

    void releaseMachSendRight(mach_port_t port) const noexcept;

    mutable std::mutex mutex_;
    ServiceBrokerConfig config_;
    ServicePolicyLayer contractPolicy_;
    std::shared_ptr<const ServiceTransport> hostTransport_;
    std::unordered_set<std::string> serviceAllowlist_;
    std::unordered_set<std::string> serviceDenylist_;
    std::unordered_map<std::string, mach_port_t> localMachServices_;
    std::unordered_map<std::string, LocalXPCService> localXPCServices_;
};

}  // namespace mosaic::xpc
