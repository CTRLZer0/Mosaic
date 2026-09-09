#pragma once

#include <mach/mach.h>

#ifndef BOOTSTRAP_NOT_PRIVILEGED
#define BOOTSTRAP_NOT_PRIVILEGED 1100
#endif
#ifndef BOOTSTRAP_UNKNOWN_SERVICE
#define BOOTSTRAP_UNKNOWN_SERVICE 1102
#endif

#ifdef __cplusplus
extern "C" {
#endif

kern_return_t bootstrap_look_up(mach_port_t bootstrapPort, const char* serviceName,
                                mach_port_t* servicePort);

#ifdef __cplusplus
}
#endif
