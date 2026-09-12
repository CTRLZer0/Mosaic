/*
 * Mosaic — graphics backend C ABI.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: C-compatible facade over the graphics backend registry for Objective-C
 * shims, diagnostics and runtime components that must not depend on C++ ABI details.
 * Changelog:
 * - 2026-08-30: expose thread-local API/backend ownership for coherent direct symbol dispatch.
 * - 2026-08-30: expose explicit unavailable/discovered/ready runtime state.
 * - 2026-08-30: expose discovered-vs-guest-ready backend state.
 * - 2026-08-30: expose per-API process policy, quarantine and ranked fallbacks.
 * - 2026-08-30: expose bounded backend inventory, name parsing and process preference.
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
    MOSAICGraphicsBackendNativeOpenGL = 8,
} MOSAICGraphicsBackend;

#define MOSAIC_GRAPHICS_BACKEND_AUTOMATIC UINT32_MAX
#define MOSAIC_GRAPHICS_BACKEND_COUNT 9u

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

typedef enum MOSAICGraphicsRuntimeState {
    MOSAICGraphicsRuntimeUnavailable = 0,
    MOSAICGraphicsRuntimeDiscovered = 1,
    MOSAICGraphicsRuntimeReady = 2,
} MOSAICGraphicsRuntimeState;

typedef struct MOSAICGraphicsBackendRequirements {
    uint32_t guestAPI;
    uint32_t excludedBackends;
    uint8_t presentation;
    uint8_t offscreen;
    uint8_t compute;
    uint8_t sharedContexts;
    uint8_t externalMemory;
    uint8_t allowTranslation;
    uint8_t allowSoftware;
    uint8_t allowHeadless;
} MOSAICGraphicsBackendRequirements;

typedef struct MOSAICGraphicsBackendInfo {
    uint32_t backend;
    uint32_t guestAPIs;
    int32_t priority;
    // `available` means the host provider/framework was discovered. It is not
    // sufficient for routing unless guestRuntimeReady is also true.
    uint8_t available;
    uint8_t guestRuntimeReady;
    uint8_t presentation;
    uint8_t offscreen;
    uint8_t compute;
    uint8_t sharedContexts;
    uint8_t externalMemory;
    uint8_t nativeHostAPI;
    uint8_t translationLayer;
    uint8_t software;
    const char* name;
} MOSAICGraphicsBackendInfo;

MOSAIC_GRAPHICS_C_EXPORT
uint32_t MOSAICGraphicsBackendGetCount(void);

MOSAIC_GRAPHICS_C_EXPORT
int MOSAICGraphicsBackendGetInfo(uint32_t index, MOSAICGraphicsBackendInfo* info);

MOSAIC_GRAPHICS_C_EXPORT
uint32_t MOSAICGraphicsBackendGetRuntimeState(uint32_t backend);

MOSAIC_GRAPHICS_C_EXPORT
int MOSAICGraphicsBackendIsAvailable(uint32_t backend);

MOSAIC_GRAPHICS_C_EXPORT
const char* MOSAICGraphicsBackendGetName(uint32_t backend);

MOSAIC_GRAPHICS_C_EXPORT
int MOSAICGraphicsBackendFromName(const char* name, uint32_t* backend);

// Returns the default MOSAIC_GRAPHICS_BACKEND preference or AUTOMATIC. API
// specific callers should use MOSAICGraphicsBackendProcessPreferenceForAPI.
MOSAIC_GRAPHICS_C_EXPORT
uint32_t MOSAICGraphicsBackendProcessPreference(void);

MOSAIC_GRAPHICS_C_EXPORT
uint32_t MOSAICGraphicsBackendProcessPreferenceForAPI(uint32_t guestAPI);

MOSAIC_GRAPHICS_C_EXPORT
uint32_t MOSAICGraphicsBackendProcessExclusionMask(void);

MOSAIC_GRAPHICS_C_EXPORT
int MOSAICGraphicsSelectBackend(const MOSAICGraphicsBackendRequirements* requirements,
                                uint32_t preferredBackend,
                                uint32_t* selectedBackend);

// Applies per-API process preference, translation/software/headless gates and
// MOSAIC_GRAPHICS_DISABLE_BACKENDS before selection.
MOSAIC_GRAPHICS_C_EXPORT
int MOSAICGraphicsSelectBackendForProcess(
    const MOSAICGraphicsBackendRequirements* requirements,
    uint32_t* selectedBackend);

// Writes the deterministic recovery chain. `count` always receives the total
// number of matching backends; callers may pass NULL/0 first to size storage.
MOSAIC_GRAPHICS_C_EXPORT
int MOSAICGraphicsRankBackendsForProcess(
    const MOSAICGraphicsBackendRequirements* requirements,
    uint32_t* backends,
    uint32_t capacity,
    uint32_t* count);

// Context providers publish ownership here after a successful make-current.
// The mapping is thread-local because GL/EGL/Vulkan current-state is thread
// scoped. Passing AUTOMATIC clears the explicit owner for the API.
MOSAIC_GRAPHICS_C_EXPORT
int MOSAICGraphicsSetCurrentBackendForAPI(uint32_t guestAPI, uint32_t backend);

MOSAIC_GRAPHICS_C_EXPORT
uint32_t MOSAICGraphicsGetCurrentBackendForAPI(uint32_t guestAPI);

MOSAIC_GRAPHICS_C_EXPORT
void* MOSAICGraphicsResolveBackendSymbol(uint32_t backend, const char* symbol);

// Resolves through the current thread owner when present, otherwise uses the
// normal process policy. This is the preferred entry point for direct guest
// API facades such as OpenGL.framework, which must use the same driver as the
// context provider that made the API current.
MOSAIC_GRAPHICS_C_EXPORT
void* MOSAICGraphicsResolveCurrentSymbol(uint32_t guestAPI, const char* symbol);

#ifdef __cplusplus
}
#endif

#undef MOSAIC_GRAPHICS_C_EXPORT
