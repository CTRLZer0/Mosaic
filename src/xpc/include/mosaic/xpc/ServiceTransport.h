/*
 * Mosaic — bootstrap/Mach transport abstraction.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The interface deliberately mirrors the transport split used by the
 * iXsystems/PureDarwin libxpc implementations while keeping Mosaic free to
 * use the platform libxpc object model on Apple systems.
 */
#pragma once

#include <mach/mach.h>

#include <memory>
#include <string_view>

namespace mosaic::xpc {

class ServiceTransport {
public:
    virtual ~ServiceTransport() = default;

    /// Resolve a service through the backing bootstrap namespace. On success,
    /// remotePort contains one send-right reference owned by the caller.
    virtual kern_return_t lookup(std::string_view serviceName,
                                 mach_port_t& remotePort) const = 0;

    /// Retain one usable send-right reference for a port already present in
    /// this task. Receive rights are converted with MAKE_SEND when necessary.
    /// The caller owns the added reference and must eventually deallocate it.
    virtual kern_return_t retainSendRight(mach_port_t port) const = 0;
};

/// Host Mach/bootstrap transport. Its implementation is derived from the
/// BSD-2-Clause iXsystems libxpc Mach transport, reduced to the operations
/// Mosaic needs for a virtual bootstrap namespace.
std::shared_ptr<const ServiceTransport> makeHostMachTransport();

}  // namespace mosaic::xpc
