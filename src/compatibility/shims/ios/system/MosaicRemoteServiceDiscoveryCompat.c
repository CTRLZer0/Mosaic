/*
 * Mosaic — RemoteServiceDiscovery compatibility surface.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * A sandboxed iOS guest has no macOS RemoteServiceDiscovery controller.
 * Preserve the typed discovery contract by reporting an empty backend.
 */
#include <errno.h>
#include <stddef.h>

typedef void* mosaic_remote_device_t;
typedef void* mosaic_remote_service_t;

mosaic_remote_device_t remote_device_copy_device_with_name(const char* name) {
    (void)name;
    return NULL;
}

mosaic_remote_service_t remote_device_copy_service(mosaic_remote_device_t device,
                                                    const char* service_name) {
    (void)device;
    (void)service_name;
    return NULL;
}

int remote_device_get_state(mosaic_remote_device_t device) {
    (void)device;
    return 0; /* disconnected / unavailable */
}

int remote_service_create_connected_socket(mosaic_remote_service_t service) {
    (void)service;
    errno = ENOTSUP;
    return -1;
}
