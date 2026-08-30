#include <mosaic/xpc/GuestIPC.h>

#include <servers/bootstrap.h>

#include <atomic>
#include <iostream>

namespace mosaic::xpc {
namespace {

std::atomic<XPCBridge*> gActiveBridge{nullptr};

xpc_connection_t connectionFromVirtualEndpoint(XPCBridge& bridge,
                                                const char* serviceName,
                                                dispatch_queue_t targetQueue) {
    const auto endpoint = bridge.acquireXPCEndpoint(serviceName);
    if (!endpoint.has_value()) {
        return nullptr;
    }

    xpc_connection_t connection = xpc_connection_create_from_endpoint(*endpoint);
    xpc_release(*endpoint);
    if (connection != nullptr && targetQueue != nullptr) {
        xpc_connection_set_target_queue(connection, targetQueue);
    }
    if (connection != nullptr && bridge.logConnections()) {
        std::cerr << "[mosaic:xpc] virtual XPC endpoint: " << serviceName << '\n';
    }
    return connection;
}

}  // namespace

ScopedGuestIPCBridge::ScopedGuestIPCBridge(XPCBridge& bridge) noexcept
    : bridge_(&bridge), previous_(gActiveBridge.exchange(&bridge)) {}

ScopedGuestIPCBridge::~ScopedGuestIPCBridge() {
    XPCBridge* expected = bridge_;
    (void)gActiveBridge.compare_exchange_strong(expected, previous_);
}

XPCBridge* activeGuestIPCBridge() noexcept {
    return gActiveBridge.load();
}

extern "C" kern_return_t mosaic_bootstrap_look_up(
    mach_port_t bootstrapPort, const char* serviceName, mach_port_t* servicePort) {
    (void)bootstrapPort;
    if (serviceName == nullptr || servicePort == nullptr) {
        return KERN_INVALID_ARGUMENT;
    }

    XPCBridge* bridge = activeGuestIPCBridge();
    if (bridge == nullptr) {
        *servicePort = MACH_PORT_NULL;
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }

    return bridge->copyMachServiceSendRight(serviceName, *servicePort);
}

extern "C" xpc_connection_t mosaic_xpc_connection_create(
    const char* serviceName, dispatch_queue_t targetQueue) {
    if (serviceName == nullptr) {
        return xpc_connection_create(nullptr, targetQueue);
    }

    XPCBridge* bridge = activeGuestIPCBridge();
    if (bridge == nullptr) {
        return nullptr;
    }

    if (xpc_connection_t connection =
            connectionFromVirtualEndpoint(*bridge, serviceName, targetQueue)) {
        return connection;
    }

    const auto resolvedName = bridge->resolveName(serviceName);
    if (!resolvedName.has_value() || !bridge->hostFallbackEnabled()) {
        return nullptr;
    }
    return xpc_connection_create(resolvedName->c_str(), targetQueue);
}

extern "C" xpc_connection_t mosaic_xpc_connection_create_mach_service(
    const char* serviceName, dispatch_queue_t targetQueue, uint64_t flags) {
    if (serviceName == nullptr) {
        return nullptr;
    }

    XPCBridge* bridge = activeGuestIPCBridge();
    if (bridge == nullptr) {
        return nullptr;
    }

    const auto resolvedName = bridge->resolveName(serviceName);
    if (!resolvedName.has_value()) {
        return nullptr;
    }

    if ((flags & XPC_CONNECTION_MACH_SERVICE_LISTENER) != 0) {
        xpc_connection_t listener = xpc_connection_create(nullptr, targetQueue);
        if (listener == nullptr) {
            return nullptr;
        }
        if (!bridge->publishXPCListener(*resolvedName, listener)) {
            xpc_release(listener);
            return nullptr;
        }
        if (bridge->logConnections()) {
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
            connectionFromVirtualEndpoint(*bridge, serviceName, targetQueue)) {
        return connection;
    }

    if (!bridge->hostFallbackEnabled()) {
        return nullptr;
    }
    return xpc_connection_create_mach_service(resolvedName->c_str(), targetQueue,
                                              flags);
}

}  // namespace mosaic::xpc
