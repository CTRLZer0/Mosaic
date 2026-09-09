#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void* xpc_object_t;
typedef xpc_object_t xpc_connection_t;
typedef xpc_object_t xpc_endpoint_t;

#ifndef XPC_CONNECTION_MACH_SERVICE_LISTENER
#define XPC_CONNECTION_MACH_SERVICE_LISTENER (1ULL << 0)
#endif

void xpc_retain(xpc_object_t object);
void xpc_release(xpc_object_t object);
xpc_connection_t xpc_connection_create(const char* name, void* targetQueue);
xpc_connection_t xpc_connection_create_mach_service(const char* name, void* targetQueue,
                                                    uint64_t flags);
xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t endpoint);
void xpc_connection_set_target_queue(xpc_connection_t connection, void* targetQueue);
xpc_endpoint_t xpc_endpoint_create(xpc_connection_t listener);

#ifdef __cplusplus
}
#endif
