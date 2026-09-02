/*
 * Mosaic — virtual bootstrap/XPC namespace tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#include <mosaic/xpc/GuestIPC.h>
#include <mosaic/xpc/ServiceBroker.h>
#include <mosaic/xpc/ServiceTransport.h>
#include <mosaic/xpc/XPCBridge.h>

#include <servers/bootstrap.h>

#include <cassert>
#include <memory>
#include <string_view>
#include <utility>

namespace {

class FakeTransport final : public mosaic::xpc::ServiceTransport {
public:
    explicit FakeTransport(mach_port_t port) : port_(port) {}

    kern_return_t lookup(std::string_view serviceName,
                         mach_port_t& remotePort) const override {
        remotePort = MACH_PORT_NULL;
        if (serviceName != "com.apple.transport-test") {
            return BOOTSTRAP_UNKNOWN_SERVICE;
        }
        const kern_return_t kr = retainSendRight(port_);
        if (kr == KERN_SUCCESS) {
            remotePort = port_;
        }
        return kr;
    }

    kern_return_t retainSendRight(mach_port_t port) const override {
        mach_port_type_t type = 0;
        kern_return_t kr = mach_port_type(mach_task_self(), port, &type);
        if (kr != KERN_SUCCESS) {
            return kr;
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

private:
    mach_port_t port_ = MACH_PORT_NULL;
};

}  // namespace

int main() {
    mosaic::xpc::XPCBridgeConfig config;
    config.useHostLaunchd = false;
    config.logConnections = false;
    config.serviceAliases.emplace("com.apple.mosaic-test", "dev.mosaic.test-service");

    mosaic::xpc::XPCBridge bridge(std::move(config));

    mach_port_t receivePort = MACH_PORT_NULL;
    assert(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE,
                              &receivePort) == KERN_SUCCESS);
    assert(bridge.registerMachService("dev.mosaic.test-service", receivePort));
    assert(!bridge.registerMachService("", receivePort));
    assert(!bridge.registerMachService("dev.mosaic.invalid", MACH_PORT_NULL));

    const auto service = bridge.lookupMachService("com.apple.mosaic-test");
    assert(service.available);
    assert(service.source == mosaic::xpc::ServiceSource::LocalMachPort);
    assert(service.resolvedName == "dev.mosaic.test-service");
    assert(service.port == receivePort);
    // lookupMachService() returns an owned send-right reference.
    assert(mach_port_deallocate(mach_task_self(), service.port) == KERN_SUCCESS);

    mach_port_t competingPort = MACH_PORT_NULL;
    assert(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE,
                              &competingPort) == KERN_SUCCESS);
    assert(!bridge.registerMachServiceIfAbsent("dev.mosaic.test-service",
                                               competingPort));
    const auto afterDuplicate = bridge.lookupMachService("com.apple.mosaic-test");
    assert(afterDuplicate.available && afterDuplicate.port == receivePort);
    assert(mach_port_deallocate(mach_task_self(), afterDuplicate.port) == KERN_SUCCESS);

    {
        mosaic::xpc::ScopedGuestIPCBridge scope(bridge);
        assert(mosaic::xpc::activeGuestIPCBridge() == &bridge);
        mach_port_t sendPort = MACH_PORT_NULL;
        assert(mosaic::xpc::mosaic_bootstrap_look_up(
                   MACH_PORT_NULL, "com.apple.mosaic-test", &sendPort) ==
               KERN_SUCCESS);
        assert(sendPort == receivePort);

        mach_port_type_t type = 0;
        assert(mach_port_type(mach_task_self(), sendPort, &type) == KERN_SUCCESS);
        assert((type & MACH_PORT_TYPE_SEND) != 0);
        assert(mach_port_deallocate(mach_task_self(), sendPort) == KERN_SUCCESS);

        mosaic::xpc::ServiceBroker nestedBroker;
        {
            mosaic::xpc::ScopedGuestIPCBridge nestedScope(nestedBroker);
            assert(mosaic::xpc::activeGuestIPCBridge() == &nestedBroker);
        }
        assert(mosaic::xpc::activeGuestIPCBridge() == &bridge);
    }
    assert(mosaic::xpc::activeGuestIPCBridge() == nullptr);

    bridge.unregisterMachService("dev.mosaic.test-service");
    const auto removed = bridge.lookupMachService("com.apple.mosaic-test");
    assert(!removed.available);
    assert(removed.failure == mosaic::xpc::ServiceFailure::NotFound);
    assert(mach_port_destroy(mach_task_self(), receivePort) == KERN_SUCCESS);
    assert(mach_port_destroy(mach_task_self(), competingPort) == KERN_SUCCESS);

    assert(bridge.registerAlias("cycle.a", "cycle.b"));
    assert(bridge.registerAlias("cycle.b", "cycle.a"));
    assert(!bridge.registerAlias("", "cycle.a"));
    assert(!bridge.registerAlias("cycle.empty", ""));
    assert(!bridge.resolveName("cycle.a").has_value());
    bridge.unregisterAlias("cycle.a");
    bridge.unregisterAlias("cycle.b");

    mosaic::xpc::XPCBridgeConfig deniedConfig;
    deniedConfig.useHostLaunchd = false;
    deniedConfig.logConnections = false;
    deniedConfig.serviceDenylist.push_back("dev.mosaic.denied");
    deniedConfig.serviceAliases.emplace("com.apple.denied", "dev.mosaic.denied");
    mosaic::xpc::XPCBridge deniedBridge(std::move(deniedConfig));
    assert(!deniedBridge.resolveName("com.apple.denied").has_value());
    mach_port_t deniedPort = MACH_PORT_NULL;
    {
        mosaic::xpc::ScopedGuestIPCBridge scope(deniedBridge);
        assert(mosaic::xpc::mosaic_bootstrap_look_up(
                   MACH_PORT_NULL, "com.apple.denied", &deniedPort) ==
               BOOTSTRAP_NOT_PRIVILEGED);
    }

    mach_port_t transportPort = MACH_PORT_NULL;
    assert(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE,
                              &transportPort) == KERN_SUCCESS);
    auto fakeTransport = std::make_shared<FakeTransport>(transportPort);

    mosaic::xpc::ServiceBrokerConfig transportConfig;
    transportConfig.useHostLaunchd = true;
    transportConfig.logConnections = false;
    transportConfig.hostTransport = fakeTransport;
    mosaic::xpc::ServiceBroker transportBroker(std::move(transportConfig));

    const auto transported =
        transportBroker.lookupMachService("com.apple.transport-test");
    assert(transported.available);
    assert(transported.source == mosaic::xpc::ServiceSource::HostTransport);
    assert(transported.port == transportPort);
    assert(mach_port_deallocate(mach_task_self(), transported.port) == KERN_SUCCESS);
    assert(mach_port_destroy(mach_task_self(), transportPort) == KERN_SUCCESS);

    mosaic::xpc::XPCBridgeConfig xpcConfig;
    xpcConfig.useHostLaunchd = false;
    xpcConfig.logConnections = false;
    mosaic::xpc::XPCBridge xpcBridge(std::move(xpcConfig));
    assert(xpcBridge.registerAlias("com.apple.virtual-xpc",
                                   "dev.mosaic.virtual-xpc"));
    {
        mosaic::xpc::ScopedGuestIPCBridge scope(xpcBridge);
        xpc_connection_t listener =
            mosaic::xpc::mosaic_xpc_connection_create_mach_service(
                "com.apple.virtual-xpc", nullptr,
                XPC_CONNECTION_MACH_SERVICE_LISTENER);
        assert(listener != nullptr);

        xpc_connection_t client =
            mosaic::xpc::mosaic_xpc_connection_create_mach_service(
                "com.apple.virtual-xpc", nullptr, 0);
        assert(client != nullptr);
        xpc_connection_set_event_handler(client, ^(xpc_object_t) {});
        xpc_connection_activate(client);
        xpc_connection_cancel(client);
        xpc_release(client);
        xpc_connection_set_event_handler(listener, ^(xpc_object_t event) {
            if (xpc_get_type(event) == XPC_TYPE_CONNECTION) {
                xpc_connection_cancel((xpc_connection_t)event);
            }
        });
        xpc_connection_activate(listener);
        xpc_connection_cancel(listener);
        xpc_release(listener);
    }
    xpcBridge.unregisterXPCEndpoint("dev.mosaic.virtual-xpc");

    return 0;
}
