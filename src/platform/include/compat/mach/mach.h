#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int kern_return_t;
typedef uint32_t mach_port_t;
typedef uint32_t mach_port_type_t;
typedef uint32_t mach_port_right_t;
typedef uint32_t mach_msg_type_name_t;
typedef mach_port_t ipc_space_t;

#ifndef KERN_SUCCESS
#define KERN_SUCCESS 0
#endif
#ifndef KERN_INVALID_ARGUMENT
#define KERN_INVALID_ARGUMENT 4
#endif
#ifndef KERN_FAILURE
#define KERN_FAILURE 5
#endif
#ifndef KERN_INVALID_RIGHT
#define KERN_INVALID_RIGHT 17
#endif
#ifndef MACH_PORT_NULL
#define MACH_PORT_NULL ((mach_port_t)0)
#endif
#ifndef MACH_PORT_DEAD
#define MACH_PORT_DEAD ((mach_port_t)~0U)
#endif
#ifndef MACH_PORT_TYPE_SEND
#define MACH_PORT_TYPE_SEND 0x00010000
#endif
#ifndef MACH_PORT_TYPE_RECEIVE
#define MACH_PORT_TYPE_RECEIVE 0x00020000
#endif
#ifndef MACH_PORT_RIGHT_SEND
#define MACH_PORT_RIGHT_SEND 0
#endif
#ifndef MACH_MSG_TYPE_MAKE_SEND
#define MACH_MSG_TYPE_MAKE_SEND 20
#endif

extern mach_port_t bootstrap_port;

ipc_space_t mach_task_self(void);
kern_return_t mach_port_type(ipc_space_t task, mach_port_t name, mach_port_type_t* type);
kern_return_t mach_port_mod_refs(ipc_space_t task, mach_port_t name, mach_port_right_t right,
                                 int delta);
kern_return_t mach_port_insert_right(ipc_space_t task, mach_port_t name, mach_port_t poly,
                                     mach_msg_type_name_t polyName);
kern_return_t mach_port_deallocate(ipc_space_t task, mach_port_t name);

#ifdef __cplusplus
}
#endif
