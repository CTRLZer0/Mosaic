#include <mosaic/xpc/GuestIPC.h>
#include <mosaic/xpc/XPCBridge.h>

#include <cassert>
#include <string>
#include <utility>

int main() {
    mosaic::xpc::XPCBridgeConfig config;
    config.useHostLaunchd = false;
    config.logConnections = false;
    config.serviceAliases.emplace("com.apple.mosaic-test", "dev.mosaic.test-service");

    mosaic::xpc::XPCBridge bridge(std::move(config));

    mach_port_t receivePort = MACH_PORT_NULL;
    assert(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE,
                              &receivePort) == KERN_SUCCESS);
    bridge.registerMachService("dev.mosaic.test-service", receivePort);

    const auto service = bridge.lookupMachService("com.apple.mosaic-test");
    assert(service.available);
    assert(service.source == mosaic::xpc::ServiceSource::LocalMachPort);
    assert(service.resolvedName == "dev.mosaic.test-service");
    assert(service.port == receivePort);

    {
        mosaic::xpc::ScopedGuestIPCBridge scope(bridge);
        mach_port_t sendPort = MACH_PORT_NULL;
        assert(mosaic::xpc::mosaic_bootstrap_look_up(
                   MACH_PORT_NULL, "com.apple.mosaic-test", &sendPort) ==
               KERN_SUCCESS);
        assert(sendPort == receivePort);

        mach_port_type_t type = 0;
        assert(mach_port_type(mach_task_self(), sendPort, &type) == KERN_SUCCESS);
        assert((type & MACH_PORT_TYPE_SEND) != 0);
        assert(mach_port_deallocate(mach_task_self(), sendPort) == KERN_SUCCESS);
    }

    bridge.unregisterMachService("dev.mosaic.test-service");
    assert(mach_port_destroy(mach_task_self(), receivePort) == KERN_SUCCESS);

    bridge.registerAlias("cycle.a", "cycle.b");
    bridge.registerAlias("cycle.b", "cycle.a");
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

    mosaic::xpc::XPCBridgeConfig xpcConfig;
    xpcConfig.useHostLaunchd = false;
    xpcConfig.logConnections = false;
    mosaic::xpc::XPCBridge xpcBridge(std::move(xpcConfig));
    {
        mosaic::xpc::ScopedGuestIPCBridge scope(xpcBridge);
        xpc_connection_t listener =
            mosaic::xpc::mosaic_xpc_connection_create_mach_service(
                "dev.mosaic.virtual-xpc", nullptr,
                XPC_CONNECTION_MACH_SERVICE_LISTENER);
        assert(listener != nullptr);

        xpc_connection_t client =
            mosaic::xpc::mosaic_xpc_connection_create_mach_service(
                "dev.mosaic.virtual-xpc", nullptr, 0);
        assert(client != nullptr);
        xpc_release(client);
        xpc_release(listener);
    }

    return 0;
}
