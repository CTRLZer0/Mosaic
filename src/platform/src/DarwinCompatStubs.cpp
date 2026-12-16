#if defined(__APPLE__)
#else

// Loader-safe Darwin Mach/XPC stubs for non-Apple hosts. Most entry points
// fail explicitly, but this is not a real Linux/Windows IPC substrate. See
// docs/LINUX_HOST_BOUNDARY_AUDIT.md before relying on any of these symbols.
#include <mach/mach.h>
#include <servers/bootstrap.h>
#include <xpc/xpc.h>

#if defined(_WIN32)
#include <mosaic/platform/DynamicLoader.h>
#endif

mach_port_t bootstrap_port = MACH_PORT_NULL;

extern "C" ipc_space_t mach_task_self(void) {
    return 1;
}

extern "C" kern_return_t mach_port_type(ipc_space_t, mach_port_t, mach_port_type_t* type) {
    if (type != nullptr) *type = 0;
    return KERN_INVALID_RIGHT;
}

extern "C" kern_return_t mach_port_mod_refs(ipc_space_t, mach_port_t, mach_port_right_t, int) {
    return KERN_INVALID_RIGHT;
}

extern "C" kern_return_t mach_port_insert_right(ipc_space_t, mach_port_t, mach_port_t,
                                                mach_msg_type_name_t) {
    return KERN_INVALID_RIGHT;
}

extern "C" kern_return_t mach_port_deallocate(ipc_space_t, mach_port_t) {
    return KERN_SUCCESS;
}

extern "C" kern_return_t bootstrap_look_up(mach_port_t, const char*, mach_port_t* servicePort) {
    if (servicePort != nullptr) *servicePort = MACH_PORT_NULL;
    return BOOTSTRAP_UNKNOWN_SERVICE;
}

extern "C" void xpc_retain(xpc_object_t) {}
extern "C" void xpc_release(xpc_object_t) {}

extern "C" xpc_connection_t xpc_connection_create(const char*, void*) {
    return nullptr;
}

extern "C" xpc_connection_t xpc_connection_create_mach_service(const char*, void*, uint64_t) {
    return nullptr;
}

extern "C" xpc_connection_t xpc_connection_create_from_endpoint(xpc_endpoint_t) {
    return nullptr;
}

extern "C" void xpc_connection_set_target_queue(xpc_connection_t, void*) {}

extern "C" xpc_endpoint_t xpc_endpoint_create(xpc_connection_t) {
    return nullptr;
}

#if defined(_WIN32)
extern "C" void* dlopen(const char* path, int) {
    return mosaic::platform::openLibrary(path);
}

extern "C" int dlclose(void* handle) {
    mosaic::platform::closeLibrary(handle);
    return 0;
}

extern "C" void* dlsym(void* handle, const char* symbol) {
    return mosaic::platform::lookupSymbol(handle, symbol);
}

extern "C" const char* dlerror(void) {
    return mosaic::platform::lastLoaderError();
}
#endif

#endif
