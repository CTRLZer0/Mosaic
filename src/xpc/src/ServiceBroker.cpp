/*
 * Mosaic — virtual bootstrap/XPC service broker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#include <mosaic/xpc/ServiceBroker.h>

#include <servers/bootstrap.h>

#include <iostream>
#include <utility>

namespace mosaic::xpc {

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
        if (service.endpoint != nullptr) {
            xpc_release(service.endpoint);
        }
        if (service.listener != nullptr) {
            xpc_release(service.listener);
        }
    }
}

void ServiceBroker::releaseMachSendRight(mach_port_t port) const noexcept {
    if (port == MACH_PORT_NULL || port == MACH_PORT_DEAD) {
        return;
    }
    (void)mach_port_deallocate(mach_task_self(), port);
}

bool ServiceBroker::isDeniedLocked(const std::string& serviceName) const {
    return serviceDenylist_.contains(serviceName);
}

bool ServiceBroker::isAllowedLocked(const std::string& serviceName) const {
    if (serviceName.empty() || isDeniedLocked(serviceName)) {
        return false;
    }
    return serviceAllowlist_.empty() || serviceAllowlist_.contains(serviceName);
}

bool ServiceBroker::isAllowed(const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    return isAllowedLocked(serviceName);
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
    const size_t maximumAliasHops = config_.serviceAliases.size();
    for (size_t hop = 0; hop <= maximumAliasHops; ++hop) {
        const auto alias = config_.serviceAliases.find(current);
        if (alias == config_.serviceAliases.end()) {
            resolvedName = std::move(current);
            return true;
        }
        if (alias->second.empty()) {
            failure = ServiceFailure::InvalidAlias;
            error = "service alias has an empty target";
            return false;
        }
        if (isDeniedLocked(alias->second)) {
            failure = ServiceFailure::PolicyDenied;
            error = "service alias target blocked by policy";
            return false;
        }
        current = alias->second;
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

ServiceInfo ServiceBroker::lookupMachService(
    const std::string& serviceName) const {
    ServiceInfo info;
    info.name = serviceName;

    bool useHostLaunchd = false;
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

        useHostLaunchd = config_.useHostLaunchd;
        shouldLog = config_.logConnections;
        transport = hostTransport_;
    }

    if (!useHostLaunchd) {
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
    if (hostTransport_->retainSendRight(port) != KERN_SUCCESS) {
        return false;
    }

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
    if (hostTransport_->retainSendRight(port) != KERN_SUCCESS) {
        return false;
    }

    bool inserted = false;
    {
        std::lock_guard lock(mutex_);
        inserted = localMachServices_.emplace(serviceName, port).second;
    }
    if (!inserted) {
        releaseMachSendRight(port);
    }
    return inserted;
}

void ServiceBroker::unregisterMachService(const std::string& serviceName) {
    mach_port_t removedPort = MACH_PORT_NULL;
    {
        std::lock_guard lock(mutex_);
        const auto service = localMachServices_.find(serviceName);
        if (service == localMachServices_.end()) {
            return;
        }
        removedPort = service->second;
        localMachServices_.erase(service);
    }
    releaseMachSendRight(removedPort);
}

bool ServiceBroker::registerXPCEndpoint(const std::string& serviceName,
                                        xpc_endpoint_t endpoint) {
    if (serviceName.empty() || endpoint == nullptr) {
        return false;
    }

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
    if (serviceName.empty() || listener == nullptr) {
        return false;
    }

    xpc_endpoint_t endpoint = xpc_endpoint_create(listener);
    if (endpoint == nullptr) {
        return false;
    }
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
        if (service == localXPCServices_.end()) {
            return;
        }
        removed = service->second;
        localXPCServices_.erase(service);
    }

    if (removed.endpoint != nullptr) {
        xpc_release(removed.endpoint);
    }
    if (removed.listener != nullptr) {
        xpc_release(removed.listener);
    }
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
    if (guestServiceName.empty() || targetServiceName.empty()) {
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
