#include <mosaic/xpc/GuestIPC.h>

#include <servers/bootstrap.h>

#include <atomic>
#include <iostream>

namespace mosaic::xpc {

namespace {

std::atomic<XPCBridge*> gActiveBridge{nullptr};

kern_return_t acquireSendRight(mach_port_t port) {
    if (port == MACH_PORT_NULL) {
        return KERN_INVALID_RIGHT;
    }

    mach_port_type_t type = 0;
    kern_return_t result = mach_port_type(mach_task_self(), port, &type);
    if (result != KERN_SUCCESS) {
        return result;
    }
    if ((type & MACH_PORT_TYPE_SEND) != 0) {
        return mach_port_mod_refs(mach_task_self(), port, MACH_PORT_RIGHT_SEND, 1);
    }
    if ((type & MACH_PORT_TYPE_RECEIVE) != 0) {
        return mach_port_insert_right(mach_task_self(), port, port,
                                      MACH_MSG_TYPE_MAKE_SEND);
    }
    return KERN_INVALID_RIGHT;
}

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
    *servicePort = MACH_PORT_NULL;

    XPCBridge* bridge = activeGuestIPCBridge();
    if (bridge == nullptr) {
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }

    const ServiceInfo service = bridge->lookupMachService(serviceName);
    if (!service.available) {
        if (service.error.find("blocked by policy") != std::string::npos) {
            return BOOTSTRAP_NOT_PRIVILEGED;
        }
        if (service.bootstrapStatus != KERN_SUCCESS) {
            return service.bootstrapStatus;
        }
        return BOOTSTRAP_UNKNOWN_SERVICE;
    }

    if (service.source == ServiceSource::LocalMachPort) {
        const kern_return_t result = acquireSendRight(service.port);
        if (result != KERN_SUCCESS) {
            return result;
        }
    }

    *servicePort = service.port;
    return KERN_SUCCESS;
}

extern "C" xpc_connection_t mosaic_xpc_connection_create(
    const char* serviceName, dispatch_queue_t targetQueue) {
    // A null name creates an anonymous listener and never needs launchd name
    // resolution, so preserving the native implementation is safe.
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
        // Named listeners are implemented as anonymous XPC listeners plus a
        // retained endpoint in Mosaic's process-local namespace. No launchd
        // registration or private entitlement is required.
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
