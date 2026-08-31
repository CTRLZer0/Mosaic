/*
 * Mosaic — virtual bootstrap/XPC service broker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: process-local namespace resolution, ownership and policy enforcement.
 * Changelog:
 * - 2026-08-30: add atomic contract policy and exact-name host authorization.
 * - 2026-08-30: harden service ownership and alias handling.
 */

#include <mosaic/xpc/ServiceBroker.h>
#include <mosaic/xpc/BootstrapCompat.h>

#include <iostream>
#include <utility>

namespace mosaic::xpc {
namespace {

bool validateContractPolicy(const ServicePolicyLayer& policy,
                            std::string* error) {
    const auto fail = [error](const char* message) {
        if (error != nullptr) *error = message;
        return false;
    };

    for (const auto& service : policy.deniedServices) {
        if (service.empty()) return fail("contract deny policy contains an empty service");
    }
    for (const auto& service : policy.hostServices) {
        if (service.empty()) return fail("contract host policy contains an empty service");
        if (policy.deniedServices.contains(service)) {
            return fail("contract policy both denies and exposes the same host service");
        }
    }
    for (const auto& [name, target] : policy.aliases) {
        if (name.empty() || target.empty()) {
            return fail("contract alias contains an empty name or target");
        }
        if (name == target) return fail("contract alias targets itself");

        std::string current = target;
        for (size_t hop = 0; hop <= policy.aliases.size(); ++hop) {
            if (current == name) return fail("contract alias cycle");
            const auto next = policy.aliases.find(current);
            if (next == policy.aliases.end()) break;
            current = next->second;
        }
    }
    return true;
}

}  // namespace

ServiceBroker::ServiceBroker(ServiceBrokerConfig config)
    : config_(std::move(config)),
      hostTransport_(config_.hostTransport ? config_.hostTransport
                                           : makeHostMachTransport()),
      serviceAllowlist_(config_.serviceAllowlist.begin(),
                        config_.serviceAllowlist.end()),
      serviceDenylist_(config_.serviceDenylist.begin(),
                       config_.serviceDenylist.end()) {}

ServiceBroker::~ServiceBroker() {
    std::unordered_map<std::string, mach_port_t> machServices;
    std::unordered_map<std::string, LocalXPCService> xpcServices;
    {
        std::lock_guard lock(mutex_);
        machServices.swap(localMachServices_);
        xpcServices.swap(localXPCServices_);
    }

    for (const auto& [name, port] : machServices) {
        (void)name;
        releaseMachSendRight(port);
    }
    for (const auto& [name, service] : xpcServices) {
        (void)name;
        if (service.endpoint != nullptr) xpc_release(service.endpoint);
        if (service.listener != nullptr) xpc_release(service.listener);
    }
}

void ServiceBroker::releaseMachSendRight(mach_port_t port) const noexcept {
    if (port == MACH_PORT_NULL || port == MACH_PORT_DEAD) return;
    (void)mach_port_deallocate(mach_task_self(), port);
}

bool ServiceBroker::isDeniedLocked(const std::string& serviceName) const {
    return serviceDenylist_.contains(serviceName) ||
           contractPolicy_.deniedServices.contains(serviceName);
}

bool ServiceBroker::isAllowedLocked(const std::string& serviceName) const {
    if (serviceName.empty() || isDeniedLocked(serviceName)) return false;
    return serviceAllowlist_.empty() || serviceAllowlist_.contains(serviceName);
}

bool ServiceBroker::isAllowed(const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    return isAllowedLocked(serviceName);
}

bool ServiceBroker::hostLookupAllowedLocked(
    const std::string& resolvedName) const {
    return config_.useHostLaunchd ||
           contractPolicy_.hostServices.contains(resolvedName);
}

bool ServiceBroker::resolveNameLocked(const std::string& serviceName,
                                      std::string& resolvedName,
                                      ServiceFailure& failure,
                                      std::string& error) const {
    failure = ServiceFailure::None;
    error.clear();

    if (!isAllowedLocked(serviceName)) {
        failure = ServiceFailure::PolicyDenied;
        error = "service blocked by policy";
        return false;
    }

    std::string current = serviceName;
    const size_t maximumAliasHops =
        contractPolicy_.aliases.size() + config_.serviceAliases.size();
    for (size_t hop = 0; hop <= maximumAliasHops; ++hop) {
        std::string target;
        if (const auto alias = contractPolicy_.aliases.find(current);
            alias != contractPolicy_.aliases.end()) {
            target = alias->second;
        } else if (const auto alias = config_.serviceAliases.find(current);
                   alias != config_.serviceAliases.end()) {
            target = alias->second;
        } else {
            resolvedName = std::move(current);
            return true;
        }

        if (target.empty()) {
            failure = ServiceFailure::InvalidAlias;
            error = "service alias has an empty target";
            return false;
        }
        if (isDeniedLocked(target)) {
            failure = ServiceFailure::PolicyDenied;
            error = "service alias target blocked by policy";
            return false;
        }
        current = std::move(target);
    }

    failure = ServiceFailure::AliasCycle;
    error = "service alias cycle";
    return false;
}

std::optional<std::string> ServiceBroker::resolveName(
    const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    std::string resolvedName;
    std::string error;
    ServiceFailure failure = ServiceFailure::None;
    if (!resolveNameLocked(serviceName, resolvedName, failure, error)) {
        return std::nullopt;
    }
    return resolvedName;
}

bool ServiceBroker::hostLookupAllowed(const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    std::string resolvedName;
    std::string error;
    ServiceFailure failure = ServiceFailure::None;
    if (!resolveNameLocked(serviceName, resolvedName, failure, error)) return false;
    return hostLookupAllowedLocked(resolvedName);
}

bool ServiceBroker::replaceContractPolicy(ServicePolicyLayer policy,
                                          std::string* error) {
    if (!validateContractPolicy(policy, error)) return false;
    std::lock_guard lock(mutex_);
    contractPolicy_ = std::move(policy);
    return true;
}

void ServiceBroker::clearContractPolicy() {
    std::lock_guard lock(mutex_);
    contractPolicy_ = {};
}

ServiceInfo ServiceBroker::lookupMachService(
    const std::string& serviceName) const {
    ServiceInfo info;
    info.name = serviceName;

    bool allowHostLookup = false;
    bool shouldLog = false;
    std::shared_ptr<const ServiceTransport> transport;
    {
        std::lock_guard lock(mutex_);
        if (!resolveNameLocked(serviceName, info.resolvedName, info.failure,
                               info.error)) {
            return info;
        }

        const auto local = localMachServices_.find(info.resolvedName);
        if (local != localMachServices_.end()) {
            if (!hostTransport_) {
                info.failure = ServiceFailure::TransportError;
                info.error = "no Mach right transport is configured";
                info.bootstrapStatus = KERN_FAILURE;
                return info;
            }

            info.bootstrapStatus = hostTransport_->retainSendRight(local->second);
            if (info.bootstrapStatus != KERN_SUCCESS) {
                info.failure = ServiceFailure::TransportError;
                info.error = "failed to retain local Mach service send right";
                return info;
            }

            info.port = local->second;
            info.source = ServiceSource::LocalMachPort;
            info.available = true;
            return info;
        }

        allowHostLookup = hostLookupAllowedLocked(info.resolvedName);
        shouldLog = config_.logConnections;
        transport = hostTransport_;
    }

    if (!allowHostLookup) {
        info.failure = ServiceFailure::NotFound;
        info.error = "service not found in Mosaic virtual namespace";
        return info;
    }
    if (!transport) {
        info.failure = ServiceFailure::TransportError;
        info.bootstrapStatus = KERN_FAILURE;
        info.error = "no host service transport is configured";
        return info;
    }

    info.bootstrapStatus = transport->lookup(info.resolvedName, info.port);
    if (info.bootstrapStatus != KERN_SUCCESS || info.port == MACH_PORT_NULL) {
        info.port = MACH_PORT_NULL;
        info.failure = info.bootstrapStatus == BOOTSTRAP_UNKNOWN_SERVICE
                           ? ServiceFailure::NotFound
                           : ServiceFailure::TransportError;
        info.error = info.failure == ServiceFailure::NotFound
                         ? "service not found in host bootstrap namespace"
                         : "host service transport lookup failed";
        return info;
    }

    info.source = ServiceSource::HostTransport;
    info.available = true;
    if (shouldLog) {
        std::cerr << "[mosaic:xpc] host service fallback: " << serviceName;
        if (info.resolvedName != serviceName) {
            std::cerr << " -> " << info.resolvedName;
        }
        std::cerr << '\n';
    }
    return info;
}

kern_return_t ServiceBroker::copyMachServiceSendRight(
    const std::string& serviceName, mach_port_t& servicePort) const {
    servicePort = MACH_PORT_NULL;
    ServiceInfo service = lookupMachService(serviceName);
    if (!service.available) {
        if (service.failure == ServiceFailure::PolicyDenied) {
            return BOOTSTRAP_NOT_PRIVILEGED;
        }
        if (service.bootstrapStatus != KERN_SUCCESS) {
            return service.bootstrapStatus;
        }
        if (service.failure == ServiceFailure::TransportError) {
            return KERN_FAILURE;
        }
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }

    servicePort = service.port;
    return KERN_SUCCESS;
}

bool ServiceBroker::registerMachService(const std::string& serviceName,
                                        mach_port_t port) {
    if (serviceName.empty() || port == MACH_PORT_NULL || port == MACH_PORT_DEAD ||
        !hostTransport_) {
        return false;
    }
    if (hostTransport_->retainSendRight(port) != KERN_SUCCESS) return false;

    mach_port_t replacedPort = MACH_PORT_NULL;
    {
        std::lock_guard lock(mutex_);
        const auto existing = localMachServices_.find(serviceName);
        if (existing != localMachServices_.end()) {
            replacedPort = existing->second;
            existing->second = port;
        } else {
            localMachServices_.emplace(serviceName, port);
        }
    }
    releaseMachSendRight(replacedPort);
    return true;
}

bool ServiceBroker::registerMachServiceIfAbsent(const std::string& serviceName,
                                                mach_port_t port) {
    if (serviceName.empty() || port == MACH_PORT_NULL || port == MACH_PORT_DEAD ||
        !hostTransport_) {
        return false;
    }
    if (hostTransport_->retainSendRight(port) != KERN_SUCCESS) return false;

    bool inserted = false;
    {
        std::lock_guard lock(mutex_);
        inserted = localMachServices_.emplace(serviceName, port).second;
    }
    if (!inserted) releaseMachSendRight(port);
    return inserted;
}

void ServiceBroker::unregisterMachService(const std::string& serviceName) {
    mach_port_t removedPort = MACH_PORT_NULL;
    {
        std::lock_guard lock(mutex_);
        const auto service = localMachServices_.find(serviceName);
        if (service == localMachServices_.end()) return;
        removedPort = service->second;
        localMachServices_.erase(service);
    }
    releaseMachSendRight(removedPort);
}

bool ServiceBroker::registerXPCEndpoint(const std::string& serviceName,
                                        xpc_endpoint_t endpoint) {
    if (serviceName.empty() || endpoint == nullptr) return false;

    xpc_retain(endpoint);
    std::lock_guard lock(mutex_);
    if (localXPCServices_.contains(serviceName)) {
        xpc_release(endpoint);
        return false;
    }
    localXPCServices_.emplace(serviceName, LocalXPCService{nullptr, endpoint});
    return true;
}

bool ServiceBroker::publishXPCListener(const std::string& serviceName,
                                       xpc_connection_t listener) {
    if (serviceName.empty() || listener == nullptr) return false;

    xpc_endpoint_t endpoint = xpc_endpoint_create(listener);
    if (endpoint == nullptr) return false;
    xpc_retain(listener);

    std::lock_guard lock(mutex_);
    if (localXPCServices_.contains(serviceName)) {
        xpc_release(listener);
        xpc_release(endpoint);
        return false;
    }
    localXPCServices_.emplace(serviceName, LocalXPCService{listener, endpoint});
    return true;
}

void ServiceBroker::unregisterXPCEndpoint(const std::string& serviceName) {
    LocalXPCService removed;
    {
        std::lock_guard lock(mutex_);
        const auto service = localXPCServices_.find(serviceName);
        if (service == localXPCServices_.end()) return;
        removed = service->second;
        localXPCServices_.erase(service);
    }

    if (removed.endpoint != nullptr) xpc_release(removed.endpoint);
    if (removed.listener != nullptr) xpc_release(removed.listener);
}

std::optional<xpc_endpoint_t> ServiceBroker::copyXPCEndpoint(
    const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    std::string resolvedName;
    std::string error;
    ServiceFailure failure = ServiceFailure::None;
    if (!resolveNameLocked(serviceName, resolvedName, failure, error)) {
        return std::nullopt;
    }

    const auto service = localXPCServices_.find(resolvedName);
    if (service == localXPCServices_.end() || service->second.endpoint == nullptr) {
        return std::nullopt;
    }

    xpc_retain(service->second.endpoint);
    return service->second.endpoint;
}

bool ServiceBroker::registerAlias(const std::string& guestServiceName,
                                  const std::string& targetServiceName) {
    if (guestServiceName.empty() || targetServiceName.empty() ||
        guestServiceName == targetServiceName) {
        return false;
    }
    std::lock_guard lock(mutex_);
    config_.serviceAliases[guestServiceName] = targetServiceName;
    return true;
}

void ServiceBroker::unregisterAlias(const std::string& guestServiceName) {
    std::lock_guard lock(mutex_);
    config_.serviceAliases.erase(guestServiceName);
}

void ServiceBroker::setHostFallback(bool enabled) {
    std::lock_guard lock(mutex_);
    config_.useHostLaunchd = enabled;
}

bool ServiceBroker::hostFallbackEnabled() const {
    std::lock_guard lock(mutex_);
    return config_.useHostLaunchd;
}

bool ServiceBroker::logConnections() const {
    std::lock_guard lock(mutex_);
    return config_.logConnections;
}

}  // namespace mosaic::xpc
