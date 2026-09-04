/*
 * Mosaic — Swift runtime compatibility delta for macOS guests on iOS.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * This image is intentionally tiny: the packaging layer re-exports Apple's
 * native iOS libswiftCore and this file supplies only macOS-only entrypoints.
 */
#include <stdbool.h>
#include <stdint.h>

/*
 * Swift Builtin.Word is pointer-width at this ABI boundary and Builtin.Int1 is
 * returned in the low integer return register. The asm names include Mach-O's
 * leading underscore because an explicit asm label bypasses C name mangling.
 */
extern bool MosaicSwiftNativeIsOSVersionAtLeast(uintptr_t major,
                                                 uintptr_t minor,
                                                 uintptr_t patch)
    __asm__("_$ss26_stdlib_isOSVersionAtLeastyBi1_Bw_BwBwtF");

__attribute__((visibility("default")))
bool MosaicSwiftIsOSVersionAtLeastOrVariantVersionAtLeast(
    uintptr_t major, uintptr_t minor, uintptr_t patch,
    uintptr_t variantMajor, uintptr_t variantMinor, uintptr_t variantPatch)
    __asm__("_$ss042_stdlib_isOSVersionAtLeastOrVariantVersiondE0yBi1_Bw_BwBwBwBwBwtF");

bool MosaicSwiftIsOSVersionAtLeastOrVariantVersionAtLeast(
    uintptr_t major, uintptr_t minor, uintptr_t patch,
    uintptr_t variantMajor, uintptr_t variantMinor, uintptr_t variantPatch) {
    (void)variantMajor;
    (void)variantMinor;
    (void)variantPatch;
    return MosaicSwiftNativeIsOSVersionAtLeast(major, minor, patch);
}

__attribute__((visibility("default")))
bool MosaicSwiftIsVariantOSVersionAtLeast(uintptr_t major,
                                          uintptr_t minor,
                                          uintptr_t patch)
    __asm__("_$ss33_stdlib_isVariantOSVersionAtLeastyBi1_Bw_BwBwtF");

bool MosaicSwiftIsVariantOSVersionAtLeast(uintptr_t major,
                                          uintptr_t minor,
                                          uintptr_t patch) {
    (void)major;
    (void)minor;
    (void)patch;
    /* Mosaic presents a native macOS guest identity, never a target variant. */
    return false;
}
