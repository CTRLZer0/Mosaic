#include <mosaic/xpc/GuestIPC.h>
#include <mosaic/xpc/ServiceBroker.h>
#include <mosaic/xpc/ServiceTransport.h>
#include <mosaic/xpc/XPCBridge.h>

#include <servers/bootstrap.h>

#include <cassert>
#include <memory>
#include <string>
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
        const kern_return_t kr = acquireSendRight(port_);
        if (kr == KERN_SUCCESS) {
            remotePort = port_;
        }
        return kr;
    }

    kern_return_t acquireSendRight(mach_port_t port) const override {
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
    assert(transported.source == mosaic::xpc::ServiceSource::HostLaunchd);
    assert(transported.port == transportPort);
    assert(mach_port_deallocate(mach_task_self(), transported.port) == KERN_SUCCESS);
    assert(mach_port_destroy(mach_task_self(), transportPort) == KERN_SUCCESS);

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
