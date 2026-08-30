/*
 * Mosaic — virtual bootstrap/XPC service broker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#include <mosaic/xpc/ServiceBroker.h>

#include <servers/bootstrap.h>

#include <algorithm>
#include <iostream>
#include <unordered_set>
#include <utility>

namespace mosaic::xpc {

ServiceBroker::ServiceBroker(ServiceBrokerConfig config)
    : config_(std::move(config)),
      hostTransport_(config_.hostTransport ? config_.hostTransport
                                           : makeHostMachTransport()) {}

ServiceBroker::~ServiceBroker() {
    std::lock_guard lock(mutex_);
    for (const auto& [name, service] : localXPCServices_) {
        (void)name;
        if (service.endpoint != nullptr) {
            xpc_release(service.endpoint);
        }
        if (service.listener != nullptr) {
            xpc_release(service.listener);
        }
    }
}

bool ServiceBroker::isDeniedLocked(const std::string& serviceName) const {
    return std::find(config_.serviceDenylist.begin(), config_.serviceDenylist.end(),
                     serviceName) != config_.serviceDenylist.end();
}

bool ServiceBroker::isAllowedLocked(const std::string& serviceName) const {
    if (serviceName.empty() || isDeniedLocked(serviceName)) {
        return false;
    }
    if (config_.serviceAllowlist.empty()) {
        return true;
    }
    return std::find(config_.serviceAllowlist.begin(), config_.serviceAllowlist.end(),
                     serviceName) != config_.serviceAllowlist.end();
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

    std::unordered_set<std::string> visited;
    std::string current = serviceName;
    for (;;) {
        if (!visited.insert(current).second) {
            failure = ServiceFailure::AliasCycle;
            error = "service alias cycle";
            return false;
        }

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
            info.port = local->second;
            info.source = ServiceSource::LocalMachPort;
            info.available = info.port != MACH_PORT_NULL;
            if (!info.available) {
                info.failure = ServiceFailure::NotFound;
                info.error = "local service has no Mach port";
            }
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
        info.error = "no host service transport is configured";
        return info;
    }

    info.bootstrapStatus = transport->lookup(info.resolvedName, info.port);
    if (info.bootstrapStatus != KERN_SUCCESS || info.port == MACH_PORT_NULL) {
        info.port = MACH_PORT_NULL;
        info.failure = info.bootstrapStatus == BOOTSTRAP_UNKNOWN_SERVICE
                           ? ServiceFailure::NotFound
                           : ServiceFailure::TransportError;
        info.error = "service not found in host bootstrap namespace";
        return info;
    }

    info.source = ServiceSource::HostLaunchd;
    info.available = true;
    if (shouldLog) {
        std::cerr << "[mosaic:xpc] host bootstrap fallback: " << serviceName;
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
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }

    if (service.source == ServiceSource::LocalMachPort) {
        std::shared_ptr<const ServiceTransport> transport;
        {
            std::lock_guard lock(mutex_);
            transport = hostTransport_;
        }
        if (!transport) {
            return KERN_FAILURE;
        }
        const kern_return_t result = transport->acquireSendRight(service.port);
        if (result != KERN_SUCCESS) {
            return result;
        }
    }

    servicePort = service.port;
    return KERN_SUCCESS;
}

void ServiceBroker::registerMachService(const std::string& serviceName,
                                        mach_port_t port) {
    std::lock_guard lock(mutex_);
    localMachServices_[serviceName] = port;
}

bool ServiceBroker::registerMachServiceIfAbsent(const std::string& serviceName,
                                                mach_port_t port) {
    std::lock_guard lock(mutex_);
    return localMachServices_.emplace(serviceName, port).second;
}

void ServiceBroker::unregisterMachService(const std::string& serviceName) {
    std::lock_guard lock(mutex_);
    localMachServices_.erase(serviceName);
}

std::optional<mach_port_t> ServiceBroker::localMachPort(
    const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    std::string resolvedName;
    std::string error;
    ServiceFailure failure = ServiceFailure::None;
    if (!resolveNameLocked(serviceName, resolvedName, failure, error)) {
        return std::nullopt;
    }
    const auto service = localMachServices_.find(resolvedName);
    if (service == localMachServices_.end()) {
        return std::nullopt;
    }
    return service->second;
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

std::optional<xpc_endpoint_t> ServiceBroker::acquireXPCEndpoint(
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

void ServiceBroker::registerAlias(const std::string& guestServiceName,
                                  const std::string& targetServiceName) {
    std::lock_guard lock(mutex_);
    config_.serviceAliases[guestServiceName] = targetServiceName;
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
