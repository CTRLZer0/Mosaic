/*
 * Mosaic — in-process CLI exit guard.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: keeps libc exit/_exit and fatal signals inside a packaged command
 *         from terminating the Mosaic host process.
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/// Resolves the real libc exit family. Safe to call more than once; invoked
/// from application launch so the interposers are linked into the main image.
__attribute__((used, visibility("default")))
void mosaic_embedded_exit_install(void);

/// Runs `fn(context)` with exit/_exit/_Exit and fatal signals converted into
/// a return. Nested invocations on the same thread restore the previous guard.
/// Host stdin/stdout/stderr are restored even if the command longjmps.
__attribute__((used, visibility("default")))
int mosaic_embedded_exit_run(int (*fn)(void* context), void* context);

#ifdef __cplusplus
}
#endif
