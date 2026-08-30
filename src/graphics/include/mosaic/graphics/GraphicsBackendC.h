/*
 * Mosaic — graphics backend C ABI.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: C-compatible facade over the graphics backend registry for Objective-C
 * shims and runtime components that must not depend on C++ ABI details.
 * Changelog:
 * - 2026-08-30: initial backend query, selection and symbol-resolution ABI.
 */
#pragma once

#include <stdint.h>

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
} MOSAICGraphicsBackend;

typedef enum MOSAICGraphicsAPI {
    MOSAICGraphicsAPIUnknown = 0,
    MOSAICGraphicsAPIMetal = 1u << 0u,
    MOSAICGraphicsAPIOpenGL = 1u << 1u,
    MOSAICGraphicsAPIOpenGLES = 1u << 2u,
    MOSAICGraphicsAPIVulkan = 1u << 3u,
    MOSAICGraphicsAPIQuartz2D = 1u << 4u,
    MOSAICGraphicsAPIRaster = 1u << 5u,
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

__attribute__((visibility("default")))
int MOSAICGraphicsBackendIsAvailable(uint32_t backend);

__attribute__((visibility("default")))
const char* MOSAICGraphicsBackendGetName(uint32_t backend);

__attribute__((visibility("default")))
int MOSAICGraphicsSelectBackend(const MOSAICGraphicsBackendRequirements* requirements,
                                uint32_t preferredBackend,
                                uint32_t* selectedBackend);

__attribute__((visibility("default")))
void* MOSAICGraphicsResolveBackendSymbol(uint32_t backend, const char* symbol);

#ifdef __cplusplus
}
#endif
