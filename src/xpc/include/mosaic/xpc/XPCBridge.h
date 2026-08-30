/*
 * Mosaic — compatibility name for the service broker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <mosaic/xpc/ServiceBroker.h>

namespace mosaic::xpc {

// Keep the public name used by the runtime while the IPC layer transitions
// from the original monolithic XPCBridge implementation to ServiceBroker.
using XPCBridgeConfig = ServiceBrokerConfig;
using XPCBridge = ServiceBroker;

}  // namespace mosaic::xpc
