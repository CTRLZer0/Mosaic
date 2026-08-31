/*
 * Mosaic — portable bootstrap declarations.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * iOS ships the bootstrap symbols in libSystem but does not ship the legacy
 * <servers/bootstrap.h> SDK header. Keep the small public surface needed by
 * Mosaic local so the XPC transport can compile for both Darwin SDK families.
 */
#pragma once

#include <mach/mach.h>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
#ifndef BOOTSTRAP_NOT_PRIVILEGED
#define BOOTSTRAP_NOT_PRIVILEGED 1100
#endif
#ifndef BOOTSTRAP_UNKNOWN_SERVICE
#define BOOTSTRAP_UNKNOWN_SERVICE 1102
#endif

#ifdef __cplusplus
extern "C" {
#endif

kern_return_t bootstrap_look_up(mach_port_t bootstrapPort,
                                 const char* serviceName,
                                 mach_port_t* servicePort);

#ifdef __cplusplus
}
#endif
#else
#include <servers/bootstrap.h>
#endif
