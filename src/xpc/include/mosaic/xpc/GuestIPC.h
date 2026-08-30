#pragma once

#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <xpc/xpc.h>

#include <mosaic/xpc/XPCBridge.h>

namespace mosaic::xpc {

// A runner process executes one guest at a time. This scope makes that guest's
// virtual service namespace visible to the C ABI shims for the entire period
// in which guest initializers, +load methods, and main can execute.
class ScopedGuestIPCBridge {
public:
    explicit ScopedGuestIPCBridge(XPCBridge& bridge) noexcept;
    ~ScopedGuestIPCBridge();

    ScopedGuestIPCBridge(const ScopedGuestIPCBridge&) = delete;
    ScopedGuestIPCBridge& operator=(const ScopedGuestIPCBridge&) = delete;

private:
    XPCBridge* bridge_ = nullptr;
    XPCBridge* previous_ = nullptr;
};

XPCBridge* activeGuestIPCBridge() noexcept;

extern "C" kern_return_t mosaic_bootstrap_look_up(
    mach_port_t bootstrapPort, const char* serviceName, mach_port_t* servicePort);

extern "C" xpc_connection_t mosaic_xpc_connection_create(
    const char* serviceName, dispatch_queue_t targetQueue);

extern "C" xpc_connection_t mosaic_xpc_connection_create_mach_service(
    const char* serviceName, dispatch_queue_t targetQueue, uint64_t flags);

}  // namespace mosaic::xpc
