/*
 * Mosaic — guest bootstrap/XPC ABI adapters.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: guest-facing bootstrap/libxpc entry points backed by ServiceBroker.
 * Changelog:
 * - 2026-08-30: gate native host XPC fallback per resolved contract policy.
 * - 2026-08-30: add process-local default broker for ApplicationRuntime.
 */

#include <mosaic/xpc/GuestIPC.h>
#include <mosaic/xpc/BootstrapCompat.h>

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string_view>

namespace mosaic::xpc {
namespace {

std::atomic<ServiceBroker*> gActiveBroker{nullptr};

bool environmentFlagEnabled(const char* name) {
    const char* value = std::getenv(name);
    if (value == nullptr || value[0] == '\0') return false;
    const std::string_view text(value);
    return text != "0" && text != "false" && text != "FALSE" &&
           text != "no" && text != "NO";
}

ServiceBrokerConfig defaultBrokerConfig() {
    ServiceBrokerConfig config;
    config.logConnections = environmentFlagEnabled("MOSAIC_XPC_TRACE");
    return config;
}

void traceLookupFailure(ServiceBroker& broker, const char* kind,
                        const char* serviceName, const char* reason) {
    if (!broker.logConnections() || serviceName == nullptr) return;
    const auto resolved = broker.resolveName(serviceName);
    std::cerr << "[MosaicXPC] lookup kind=" << kind
              << " service=" << serviceName
              << " resolved=" << (resolved.has_value() ? *resolved : "-")
              << " result=missing reason=" << reason << '\n';
}

xpc_connection_t connectionFromVirtualEndpoint(ServiceBroker& broker,
                                                const char* serviceName,
                                                dispatch_queue_t targetQueue) {
    const auto endpoint = broker.copyXPCEndpoint(serviceName);
    if (!endpoint.has_value()) return nullptr;

    xpc_connection_t connection = xpc_connection_create_from_endpoint(*endpoint);
    xpc_release(*endpoint);
    if (connection != nullptr && targetQueue != nullptr) {
        xpc_connection_set_target_queue(connection, targetQueue);
    }
    if (connection != nullptr && broker.logConnections()) {
        std::cerr << "[mosaic:xpc] virtual XPC endpoint: " << serviceName << '\n';
    }
    return connection;
}

}  // namespace

ScopedGuestIPCBridge::ScopedGuestIPCBridge(ServiceBroker& broker) noexcept
    : broker_(&broker), previous_(gActiveBroker.exchange(&broker)) {}

ScopedGuestIPCBridge::~ScopedGuestIPCBridge() {
    ServiceBroker* expected = broker_;
    (void)gActiveBroker.compare_exchange_strong(expected, previous_);
}

ServiceBroker& defaultGuestIPCBridge() {
    static ServiceBroker broker(defaultBrokerConfig());
    return broker;
}

ServiceBroker* activeGuestIPCBridge() noexcept {
    return gActiveBroker.load();
}

extern "C" kern_return_t mosaic_bootstrap_look_up(
    mach_port_t bootstrapPort, const char* serviceName, mach_port_t* servicePort) {
    (void)bootstrapPort;
    if (serviceName == nullptr || servicePort == nullptr) {
        return KERN_INVALID_ARGUMENT;
    }

    ServiceBroker* broker = activeGuestIPCBridge();
    if (broker == nullptr) {
        *servicePort = MACH_PORT_NULL;
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }

    const kern_return_t status = broker->copyMachServiceSendRight(serviceName, *servicePort);
    if (status != KERN_SUCCESS) {
        traceLookupFailure(*broker, "bootstrap", serviceName,
                           status == BOOTSTRAP_NOT_PRIVILEGED ? "policy-denied" : "unavailable");
    }
    return status;
}

extern "C" xpc_connection_t mosaic_xpc_connection_create(
    const char* serviceName, dispatch_queue_t targetQueue) {
    if (serviceName == nullptr) {
        return xpc_connection_create(nullptr, targetQueue);
    }

    ServiceBroker* broker = activeGuestIPCBridge();
    if (broker == nullptr) return nullptr;

    if (xpc_connection_t connection =
            connectionFromVirtualEndpoint(*broker, serviceName, targetQueue)) {
        return connection;
    }

    const auto resolvedName = broker->resolveName(serviceName);
    if (!resolvedName.has_value()) {
        traceLookupFailure(*broker, "xpc-create", serviceName, "unresolved-name");
        return nullptr;
    }
    if (!broker->hostLookupAllowed(serviceName)) {
        traceLookupFailure(*broker, "xpc-create", serviceName,
                           "no-virtual-endpoint-or-host-contract");
        return nullptr;
    }
    return xpc_connection_create(resolvedName->c_str(), targetQueue);
}

extern "C" xpc_connection_t mosaic_xpc_connection_create_mach_service(
    const char* serviceName, dispatch_queue_t targetQueue, uint64_t flags) {
    if (serviceName == nullptr) return nullptr;

    ServiceBroker* broker = activeGuestIPCBridge();
    if (broker == nullptr) return nullptr;

    const auto resolvedName = broker->resolveName(serviceName);
    if (!resolvedName.has_value()) {
        traceLookupFailure(*broker, "xpc-mach-service", serviceName, "unresolved-name");
        return nullptr;
    }

    if ((flags & XPC_CONNECTION_MACH_SERVICE_LISTENER) != 0) {
        // Native libxpc supports anonymous listeners and endpoints. Mosaic
        // publishes that endpoint under the guest's virtual service name rather
        // than asking iOS launchd to register a macOS-only Mach service name.
        xpc_connection_t listener = xpc_connection_create(nullptr, targetQueue);
        if (listener == nullptr) return nullptr;
        if (!broker->publishXPCListener(*resolvedName, listener)) {
            xpc_release(listener);
            return nullptr;
        }
        if (broker->logConnections()) {
            std::cerr << "[mosaic:xpc] published virtual XPC service: "
                      << serviceName;
            if (*resolvedName != serviceName) {
                std::cerr << " -> " << *resolvedName;
            }
            std::cerr << '\n';
        }
        return listener;
    }

    if (xpc_connection_t connection =
            connectionFromVirtualEndpoint(*broker, serviceName, targetQueue)) {
        return connection;
    }

    if (!broker->hostLookupAllowed(serviceName)) {
        traceLookupFailure(*broker, "xpc-mach-service", serviceName,
                           "no-virtual-endpoint-or-host-contract");
        return nullptr;
    }
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
    // iOS exposes XPC endpoints but marks the named Mach-service constructor
    // unavailable. Virtual listeners/endpoints above remain the supported path.
    return nullptr;
#else
    return xpc_connection_create_mach_service(resolvedName->c_str(), targetQueue,
                                              flags);
#endif
}

}  // namespace mosaic::xpc
