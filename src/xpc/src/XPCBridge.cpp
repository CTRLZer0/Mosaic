#include <mosaic/xpc/XPCBridge.h>

#include <servers/bootstrap.h>

#include <algorithm>
#include <iostream>
#include <unordered_set>
#include <utility>

namespace mosaic::xpc {

XPCBridge::XPCBridge(XPCBridgeConfig config) : config_(std::move(config)) {}

XPCBridge::~XPCBridge() {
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

bool XPCBridge::isDeniedLocked(const std::string& serviceName) const {
    return std::find(config_.serviceDenylist.begin(), config_.serviceDenylist.end(),
                     serviceName) != config_.serviceDenylist.end();
}

bool XPCBridge::isAllowedLocked(const std::string& serviceName) const {
    if (serviceName.empty() || isDeniedLocked(serviceName)) {
        return false;
    }
    if (config_.serviceAllowlist.empty()) {
        return true;
    }
    return std::find(config_.serviceAllowlist.begin(), config_.serviceAllowlist.end(),
                     serviceName) != config_.serviceAllowlist.end();
}

bool XPCBridge::isAllowed(const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    return isAllowedLocked(serviceName);
}

bool XPCBridge::resolveNameLocked(const std::string& serviceName,
                                  std::string& resolvedName,
                                  std::string& error) const {
    if (!isAllowedLocked(serviceName)) {
        error = "service blocked by policy";
        return false;
    }

    std::unordered_set<std::string> visited;
    std::string current = serviceName;
    for (;;) {
        if (!visited.insert(current).second) {
            error = "service alias cycle";
            return false;
        }
        const auto alias = config_.serviceAliases.find(current);
        if (alias == config_.serviceAliases.end()) {
            resolvedName = std::move(current);
            return true;
        }
        if (alias->second.empty()) {
            error = "service alias has an empty target";
            return false;
        }
        if (isDeniedLocked(alias->second)) {
            error = "service alias target blocked by policy";
            return false;
        }
        current = alias->second;
    }
}

std::optional<std::string> XPCBridge::resolveName(
    const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    std::string resolvedName;
    std::string error;
    if (!resolveNameLocked(serviceName, resolvedName, error)) {
        return std::nullopt;
    }
    return resolvedName;
}

kern_return_t XPCBridge::lookupHost(const std::string& serviceName,
                                    mach_port_t& port) const {
    port = MACH_PORT_NULL;
    return bootstrap_look_up(bootstrap_port, serviceName.c_str(), &port);
}

ServiceInfo XPCBridge::lookupMachService(const std::string& serviceName) const {
    ServiceInfo info;
    info.name = serviceName;

    bool useHostLaunchd = false;
    bool shouldLog = false;
    {
        std::lock_guard lock(mutex_);
        if (!resolveNameLocked(serviceName, info.resolvedName, info.error)) {
            return info;
        }
        const auto local = localMachServices_.find(info.resolvedName);
        if (local != localMachServices_.end()) {
            info.port = local->second;
            info.source = ServiceSource::LocalMachPort;
            info.available = info.port != MACH_PORT_NULL;
            if (!info.available) {
                info.error = "local service has no Mach port";
            }
            return info;
        }
        useHostLaunchd = config_.useHostLaunchd;
        shouldLog = config_.logConnections;
    }

    if (!useHostLaunchd) {
        info.error = "service not found in Mosaic virtual namespace";
        return info;
    }

    info.bootstrapStatus = lookupHost(info.resolvedName, info.port);
    if (info.bootstrapStatus != KERN_SUCCESS || info.port == MACH_PORT_NULL) {
        info.port = MACH_PORT_NULL;
        info.error = "service not found in host launchd namespace";
        return info;
    }

    info.source = ServiceSource::HostLaunchd;
    info.available = true;
    if (shouldLog) {
        std::cerr << "[mosaic:xpc] host launchd fallback: " << serviceName;
        if (info.resolvedName != serviceName) {
            std::cerr << " -> " << info.resolvedName;
        }
        std::cerr << '\n';
    }
    return info;
}

void XPCBridge::registerMachService(const std::string& serviceName,
                                    mach_port_t port) {
    std::lock_guard lock(mutex_);
    localMachServices_[serviceName] = port;
}

bool XPCBridge::registerMachServiceIfAbsent(const std::string& serviceName,
                                            mach_port_t port) {
    std::lock_guard lock(mutex_);
    return localMachServices_.emplace(serviceName, port).second;
}

void XPCBridge::unregisterMachService(const std::string& serviceName) {
    std::lock_guard lock(mutex_);
    localMachServices_.erase(serviceName);
}

std::optional<mach_port_t> XPCBridge::localMachPort(
    const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    std::string resolvedName;
    std::string error;
    if (!resolveNameLocked(serviceName, resolvedName, error)) {
        return std::nullopt;
    }
    const auto service = localMachServices_.find(resolvedName);
    if (service == localMachServices_.end()) {
        return std::nullopt;
    }
    return service->second;
}

bool XPCBridge::registerXPCEndpoint(const std::string& serviceName,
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
    localXPCServices_.emplace(serviceName,
                              LocalXPCService{nullptr, endpoint});
    return true;
}

bool XPCBridge::publishXPCListener(const std::string& serviceName,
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
    localXPCServices_.emplace(serviceName,
                              LocalXPCService{listener, endpoint});
    return true;
}

void XPCBridge::unregisterXPCEndpoint(const std::string& serviceName) {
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

std::optional<xpc_endpoint_t> XPCBridge::acquireXPCEndpoint(
    const std::string& serviceName) const {
    std::lock_guard lock(mutex_);
    std::string resolvedName;
    std::string error;
    if (!resolveNameLocked(serviceName, resolvedName, error)) {
        return std::nullopt;
    }
    const auto service = localXPCServices_.find(resolvedName);
    if (service == localXPCServices_.end() || service->second.endpoint == nullptr) {
        return std::nullopt;
    }
    xpc_retain(service->second.endpoint);
    return service->second.endpoint;
}

void XPCBridge::registerAlias(const std::string& guestServiceName,
                              const std::string& targetServiceName) {
    std::lock_guard lock(mutex_);
    config_.serviceAliases[guestServiceName] = targetServiceName;
}

void XPCBridge::unregisterAlias(const std::string& guestServiceName) {
    std::lock_guard lock(mutex_);
    config_.serviceAliases.erase(guestServiceName);
}

void XPCBridge::setHostFallback(bool enabled) {
    std::lock_guard lock(mutex_);
    config_.useHostLaunchd = enabled;
}

bool XPCBridge::hostFallbackEnabled() const {
    std::lock_guard lock(mutex_);
    return config_.useHostLaunchd;
}

bool XPCBridge::logConnections() const {
    std::lock_guard lock(mutex_);
    return config_.logConnections;
}

}  // namespace mosaic::xpc
