/*
 * Mosaic — provider-neutral desktop OpenGL compatibility facade.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Resolves an OpenGL entry point through the backend that owns the current
// thread context. Process policy is used only when no owner is published.
void* MOSAICOpenGLResolveCurrentSymbol(const char* symbol);

// Desktop-facing identity/query operations shared by native shims and
// translated-runtime adapters. Returned strings have process lifetime.
const unsigned char* MOSAICOpenGLGetString(uint32_t name);
const unsigned char* MOSAICOpenGLGetStringi(uint32_t name, uint32_t index);
int MOSAICOpenGLGetInteger(uint32_t pname, int32_t* value);
uint32_t MOSAICOpenGLGetError(void);

// Platform adapter for desktop-OpenGL contexts used by CGL/NSOpenGL facades.
// The opaque context is owned by mosaic_graphics and must never be dereferenced
// by compatibility layers. A null context clears the current desktop context.
typedef void* MOSAICDesktopOpenGLContext;
int MOSAICOpenGLCreateDesktopContext(MOSAICDesktopOpenGLContext shared,
                                     MOSAICDesktopOpenGLContext* context);
void MOSAICOpenGLDestroyDesktopContext(MOSAICDesktopOpenGLContext context);
int MOSAICOpenGLMakeDesktopContextCurrent(MOSAICDesktopOpenGLContext context);

#ifdef __cplusplus
}
#endif
