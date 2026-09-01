/*
 * Mosaic — WebGPU compatibility facade.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: guest-facing WebGPU facade readiness contract. The actual wgpu*
 * exports are generated from the pinned webgpu.h into ABI-transparent ARM64
 * trampolines and resolve to the optional Dawn/Metal provider.
 * Changelog:
 * - 2026-08-30: initial generated-facade readiness bridge.
 */
#include <mosaic/graphics/GraphicsBackendC.h>

#include <stdint.h>

#if defined(__APPLE__)
#define MOSAIC_WEAK_IMPORT __attribute__((weak_import))
#else
#define MOSAIC_WEAK_IMPORT __attribute__((weak))
#endif

extern const uint32_t MOSAICWebGPUGeneratedABIVersion MOSAIC_WEAK_IMPORT;
extern const uint32_t MOSAICWebGPUGeneratedSymbolCount MOSAIC_WEAK_IMPORT;
extern uint32_t MOSAICWebGPUMissingTargetCount MOSAIC_WEAK_IMPORT;
extern const char MOSAICWebGPUGeneratedGitBlob[] MOSAIC_WEAK_IMPORT;

__attribute__((visibility("default")))
int MOSAICWebGPUGuestFacadeReady(void) {
    if (&MOSAICWebGPUGeneratedABIVersion == 0 ||
        &MOSAICWebGPUGeneratedSymbolCount == 0 ||
        &MOSAICWebGPUMissingTargetCount == 0) {
        return 0;
    }
    if (MOSAICWebGPUGeneratedABIVersion != 1u ||
        MOSAICWebGPUGeneratedSymbolCount < 50u ||
        MOSAICWebGPUMissingTargetCount != 0u) {
        return 0;
    }
    return MOSAICGraphicsBackendIsAvailable(MOSAICGraphicsBackendDawnMetal);
}

__attribute__((visibility("default")))
const char* MOSAICWebGPUGuestFacadeGitBlob(void) {
    return &MOSAICWebGPUGeneratedGitBlob != 0
        ? MOSAICWebGPUGeneratedGitBlob
        : "unavailable";
}
