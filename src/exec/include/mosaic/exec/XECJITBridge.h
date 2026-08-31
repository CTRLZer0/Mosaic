/*
 * Mosaic — XEC JIT compatibility C bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: process-wide C ABI used by Apple dyld interposes to virtualize JIT
 * code-cache metadata without exposing C++ implementation details.
 * Changelog:
 * - 2026-09-01: initial MAP_JIT/protection bridge contract.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    MOSAIC_XEC_GUEST_PROT_NONE = 0,
    MOSAIC_XEC_GUEST_PROT_READ = 1U << 0U,
    MOSAIC_XEC_GUEST_PROT_WRITE = 1U << 1U,
    MOSAIC_XEC_GUEST_PROT_EXEC = 1U << 2U,
};

typedef struct MosaicXECJITMutation {
    uintptr_t base;
    size_t length;
    uint64_t previous_generation;
    uint64_t generation;
} MosaicXECJITMutation;

typedef struct MosaicXECJITRegion {
    uintptr_t base;
    size_t length;
    uint8_t guest_protection;
    uint64_t generation;
} MosaicXECJITRegion;

/// Activates a new runner-generation JIT compatibility session and clears old
/// region metadata. Returns 1 on success.
int MosaicXECJITActivate(void);

/// Deactivates compatibility and drops all current region metadata.
void MosaicXECJITDeactivate(void);

int MosaicXECJITIsActive(void);

int MosaicXECJITRegister(void* base,
                         size_t length,
                         uint8_t guest_protection,
                         MosaicXECJITMutation* mutation);
int MosaicXECJITProtect(void* base,
                        size_t length,
                        uint8_t guest_protection,
                        MosaicXECJITMutation* mutation);
int MosaicXECJITMarkDirty(void* base,
                          size_t length,
                          MosaicXECJITMutation* mutation);
int MosaicXECJITUnregister(void* base, size_t length);
int MosaicXECJITLookup(const void* address, MosaicXECJITRegion* region);

/// Converts guest logical permissions into the permissions an adapter may give
/// the real host mapping. Execute is always removed. Execute-only code becomes
/// host-readable so XEC can decode it while it remains CPU-NX.
uint8_t MosaicXECJITHostProtection(uint8_t guest_protection);

/// Thread-local diagnostic from the most recent failed bridge operation.
const char* MosaicXECJITLastError(void);

#ifdef __cplusplus
}
#endif
