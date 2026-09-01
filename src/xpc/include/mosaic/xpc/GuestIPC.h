/*
 * Mosaic — guest bootstrap/XPC ABI adapters.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: guest-facing bootstrap/libxpc entry points backed by ServiceBroker.
 * Changelog:
 * - 2026-08-30: expose the runner-default broker for compatibility policy materialization.
 * - 2026-08-30: initial virtual bootstrap/XPC ABI bridge.
 */
#pragma once

#include <dispatch/dispatch.h>
#include <mach/mach.h>
#include <xpc/xpc.h>

#include <mosaic/xpc/ServiceBroker.h>

namespace mosaic::xpc {

// A runner process executes one guest at a time. This scope makes that guest's
// virtual service namespace visible to the C ABI shims for the entire period
// in which guest initializers, +load methods, main and guest worker threads run.
class ScopedGuestIPCBridge {
public:
    explicit ScopedGuestIPCBridge(ServiceBroker& broker) noexcept;
    ~ScopedGuestIPCBridge();

    ScopedGuestIPCBridge(const ScopedGuestIPCBridge&) = delete;
    ScopedGuestIPCBridge& operator=(const ScopedGuestIPCBridge&) = delete;

private:
    ServiceBroker* broker_ = nullptr;
    ServiceBroker* previous_ = nullptr;
};

/// Process-local broker used by the standard ApplicationRuntime. Compatibility
/// setup can populate it before guest execution without adding IPC state to the
/// ApplicationRuntime public header.
ServiceBroker& defaultGuestIPCBridge();
ServiceBroker* activeGuestIPCBridge() noexcept;

extern "C" kern_return_t mosaic_bootstrap_look_up(
    mach_port_t bootstrapPort, const char* serviceName, mach_port_t* servicePort);

extern "C" xpc_connection_t mosaic_xpc_connection_create(
    const char* serviceName, dispatch_queue_t targetQueue);

extern "C" xpc_connection_t mosaic_xpc_connection_create_mach_service(
    const char* serviceName, dispatch_queue_t targetQueue, uint64_t flags);

}  // namespace mosaic::xpc
