/*
 * Mosaic — graphics backend C ABI.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: C-compatible facade over the graphics backend registry for Objective-C
 * shims and runtime components that must not depend on C++ ABI details.
 * Changelog:
 * - 2026-08-30: add Dawn/WebGPU identifiers and portable symbol visibility.
 * - 2026-08-30: initial backend query, selection and symbol-resolution ABI.
 */
#pragma once

#include <stdint.h>

#if defined(_WIN32)
#define MOSAIC_GRAPHICS_C_EXPORT __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#define MOSAIC_GRAPHICS_C_EXPORT __attribute__((visibility("default")))
#else
#define MOSAIC_GRAPHICS_C_EXPORT
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum MOSAICGraphicsBackend {
    MOSAICGraphicsBackendNativeMetal = 0,
    MOSAICGraphicsBackendANGLE = 1,
    MOSAICGraphicsBackendMoltenVK = 2,
    MOSAICGraphicsBackendNativeOpenGLES = 3,
    MOSAICGraphicsBackendNativeCoreGraphics = 4,
    MOSAICGraphicsBackendSoftwareRaster = 5,
    MOSAICGraphicsBackendHeadless = 6,
    MOSAICGraphicsBackendDawnMetal = 7,
} MOSAICGraphicsBackend;

#define MOSAIC_GRAPHICS_BACKEND_AUTOMATIC UINT32_MAX

typedef enum MOSAICGraphicsAPI {
    MOSAICGraphicsAPIUnknown = 0,
    MOSAICGraphicsAPIMetal = 1u << 0u,
    MOSAICGraphicsAPIOpenGL = 1u << 1u,
    MOSAICGraphicsAPIOpenGLES = 1u << 2u,
    MOSAICGraphicsAPIVulkan = 1u << 3u,
    MOSAICGraphicsAPIQuartz2D = 1u << 4u,
    MOSAICGraphicsAPIRaster = 1u << 5u,
    MOSAICGraphicsAPIWebGPU = 1u << 6u,
} MOSAICGraphicsAPI;

typedef struct MOSAICGraphicsBackendRequirements {
    uint32_t guestAPI;
    uint8_t presentation;
    uint8_t offscreen;
    uint8_t compute;
    uint8_t sharedContexts;
    uint8_t externalMemory;
    uint8_t allowTranslation;
    uint8_t allowSoftware;
    uint8_t allowHeadless;
} MOSAICGraphicsBackendRequirements;

MOSAIC_GRAPHICS_C_EXPORT
int MOSAICGraphicsBackendIsAvailable(uint32_t backend);

MOSAIC_GRAPHICS_C_EXPORT
const char* MOSAICGraphicsBackendGetName(uint32_t backend);

MOSAIC_GRAPHICS_C_EXPORT
int MOSAICGraphicsSelectBackend(const MOSAICGraphicsBackendRequirements* requirements,
                                uint32_t preferredBackend,
                                uint32_t* selectedBackend);

MOSAIC_GRAPHICS_C_EXPORT
void* MOSAICGraphicsResolveBackendSymbol(uint32_t backend, const char* symbol);

#ifdef __cplusplus
}
#endif

#undef MOSAIC_GRAPHICS_C_EXPORT
