/*
 * Copyright 2014-2015 iXsystems, Inc.
 * All rights reserved
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted providing that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
 * DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
 * STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING
 * IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 * POSSIBILITY OF SUCH DAMAGE.
 *
 * Mosaic adaptation, 2026.
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Derived from jceel/libxpc transports/mach.c and the corresponding
 * PureDarwin/XPC transport. Mosaic keeps only service lookup and send-right
 * management because Apple's libxpc remains the message/object backend.
 */

#include <mosaic/xpc/ServiceTransport.h>
#include <mosaic/xpc/BootstrapCompat.h>

#include <memory>
#include <string>

namespace mosaic::xpc {
namespace {

class HostMachTransport final : public ServiceTransport {
public:
    kern_return_t lookup(std::string_view serviceName,
                         mach_port_t& remotePort) const override {
        remotePort = MACH_PORT_NULL;
        if (serviceName.empty()) {
            return BOOTSTRAP_UNKNOWN_SERVICE;
        }

        const std::string name(serviceName);
        return bootstrap_look_up(bootstrap_port, name.c_str(), &remotePort);
    }

    kern_return_t retainSendRight(mach_port_t port) const override {
        if (port == MACH_PORT_NULL || port == MACH_PORT_DEAD) {
            return KERN_INVALID_RIGHT;
        }

        mach_port_type_t type = 0;
        const kern_return_t result = mach_port_type(mach_task_self(), port, &type);
        if (result != KERN_SUCCESS) {
            return result;
        }

        if ((type & MACH_PORT_TYPE_SEND) != 0) {
            return mach_port_mod_refs(mach_task_self(), port,
                                      MACH_PORT_RIGHT_SEND, 1);
        }
        if ((type & MACH_PORT_TYPE_RECEIVE) != 0) {
            return mach_port_insert_right(mach_task_self(), port, port,
                                          MACH_MSG_TYPE_MAKE_SEND);
        }
        return KERN_INVALID_RIGHT;
    }
};

}  // namespace

std::shared_ptr<const ServiceTransport> makeHostMachTransport() {
    static const auto transport = std::make_shared<HostMachTransport>();
    return transport;
}

}  // namespace mosaic::xpc
