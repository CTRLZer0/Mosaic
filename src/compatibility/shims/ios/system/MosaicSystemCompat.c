/*
 * Mosaic — libSystem compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS system SDK compatibility shim.
 * Changelog: 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#include <mach-o/dyld.h>
#include <dlfcn.h>
#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdio.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// macOS launchers such as Chromium locate their main framework relative to
// their executable. Inside Mosaic the real process executable is MosaicAOT,
// so expose the staged guest path instead. Every other libSystem symbol is
// re-exported by this facade and remains native.
int _NSGetExecutablePath(char* buffer, uint32_t* bufferSize) {
    const char* guestPath = getenv("MOSAIC_GUEST_EXECUTABLE_PATH");
    if (guestPath == NULL || guestPath[0] == '\0') {
        guestPath = "/MosaicGuest.app/Contents/MacOS/MosaicGuest";
    }
    const size_t required = strlen(guestPath) + 1;
    if (bufferSize == NULL) {
        return -1;
    }
    if (buffer == NULL || *bufferSize < required) {
        *bufferSize = (uint32_t)required;
        return -1;
    }
    memcpy(buffer, guestPath, required);
    *bufferSize = (uint32_t)required;
    return 0;
}

// macOS esporta da libsystem_pthread le API di write-protection JIT
// (pthread_jit_write_protect_np / _supported_np), usate da Chromium per il
// JIT; iOS non le espone ai processi senza entitlement JIT, quindi il
// re-export di libSystem in MSys non può fornirle. Stub inerti: il guest si
// carica e Chromium, vedendo "non supportato", evita il percorso JIT.
__attribute__((visibility("default")))
int pthread_jit_write_protect_supported_np(void) {
    return 0;
}

__attribute__((visibility("default")))
void pthread_jit_write_protect_np(int enabled) {
    (void)enabled;
}

// Chromium's PartitionAddressSpace reserves multi-gigabyte, PROT_NONE
// regions during framework initialization. Keep the native mmap implementation
// but expose the exact request in the runner log when the reservation fails;
// this is deliberately limited to huge mappings so normal guest allocations
// are not slowed down or flooded with diagnostics.
typedef void* (*MosaicNativeMmap)(void*, size_t, int, int, int, off_t);

__attribute__((visibility("default")))
void* mmap(void* address, size_t length, int protection, int flags,
           int descriptor, off_t offset) {
    static MosaicNativeMmap nativeMmap = NULL;
    if (nativeMmap == NULL) {
        nativeMmap = (MosaicNativeMmap)dlsym(RTLD_NEXT, "mmap");
    }
    if (nativeMmap == NULL) {
        errno = ENOSYS;
        return MAP_FAILED;
    }
    void* result = nativeMmap(address, length, protection, flags, descriptor, offset);
    int initialErrno = result == MAP_FAILED ? errno : 0;
    int noReserveRetried = 0;
    int trimmedReservationRetried = 0;

    // Chromium's desktop PartitionAddressSpace asks for a very large sparse
    // PROT_NONE reservation. iOS can reject that request even though no
    // physical pages are needed. Retry only this reservation class with
    // MAP_NORESERVE when the platform provides it; all ordinary mappings keep
    // the native behavior and flags unchanged.
#ifdef MAP_NORESERVE
    if (result == MAP_FAILED && length >= ((size_t)1 << 30) &&
        protection == PROT_NONE && (flags & MAP_NORESERVE) == 0) {
        noReserveRetried = 1;
        result = nativeMmap(address, length, protection, flags | MAP_NORESERVE,
                            descriptor, offset);
    }
#endif
    // The desktop Chromium pool is 32 GiB plus a 2 GiB alignment/guard
    // margin. iPadOS commonly rejects the 34 GiB request at the VM limit even
    // though the two 16 GiB pools themselves fit. Preserve the pool geometry
    // and retry only that exact reservation at 32 GiB; the allocator never
    // uses the trailing margin as an addressable pool.
    if (result == MAP_FAILED && length == ((size_t)34 << 30) &&
        protection == PROT_NONE) {
        trimmedReservationRetried = 1;
        result = nativeMmap(address, (size_t)32 << 30, protection, flags,
                            descriptor, offset);
    }
    if (length >= (size_t)1 << 30) {
        char message[224];
        int count = snprintf(message, sizeof(message),
                              "[MosaicSys] mmap huge len=%zu prot=0x%x flags=0x%x retry=%s result=%p errno=%d\n",
                              length, protection, flags,
                              trimmedReservationRetried ? "trim32g" :
                              (noReserveRetried ? "noreserve" : "none"),
                              result, result == MAP_FAILED ? errno : 0);
        if (count > 0) {
            (void)write(STDERR_FILENO, message,
                        (size_t)(count < (int)sizeof(message) ? count : (int)sizeof(message)));
        }
    }
    return result;
}


// ===== GENERATED-STUB-BLOCK-BEGIN =====
/* ---- funzioni stub (generate) ---- */
__attribute__((used, visibility("default"))) void* responsibility_get_pid_responsible_for_pid(void) { return 0; }
__attribute__((used, visibility("default"))) void* responsibility_spawnattrs_setdisclaim(void) { return 0; }
// ===== GENERATED-STUB-BLOCK-END =====
