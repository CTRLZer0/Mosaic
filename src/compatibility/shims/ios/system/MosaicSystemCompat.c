/*
 * Mosaic — libSystem compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS system SDK compatibility shim.
 * Changelog: 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <dlfcn.h>
#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>
#include <spawn.h>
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

// iOS does not expose the desktop pthread JIT controls through libSystem.
// Report the feature as unavailable so the guest selects its non-JIT path.
__attribute__((visibility("default")))
int pthread_jit_write_protect_supported_np(void) {
    return 0;
}

__attribute__((visibility("default")))
void pthread_jit_write_protect_np(int enabled) {
    (void)enabled;
}

// Chromium's PartitionAddressSpace reserves multi-gigabyte PROT_NONE regions
// during startup. iOS may reject the mmap spelling even though the request is
// virtual-only. The fallback below uses the public Mach VM interface,
// preserving the requested address-space geometry without committing pages.
typedef void* (*MosaicNativeMmap)(void*, size_t, int, int, int, off_t);

static void* MosaicAllocateVirtualReservation(size_t length) {
    vm_address_t address = 0;
    kern_return_t status = vm_allocate(
        mach_task_self(), &address, (vm_size_t)length, VM_FLAGS_ANYWHERE);
    if (status != KERN_SUCCESS) {
        errno = ENOMEM;
        return MAP_FAILED;
    }
    status = vm_protect(
        mach_task_self(), address, (vm_size_t)length, FALSE, VM_PROT_NONE);
    if (status != KERN_SUCCESS) {
        vm_deallocate(mach_task_self(), address, (vm_size_t)length);
        errno = ENOMEM;
        return MAP_FAILED;
    }
    return (void*)(uintptr_t)address;
}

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
    int noReserveRetried = 0;
    int machReservationRetried = 0;

    // Retry only sparse PROT_NONE reservations. Ordinary mappings retain the
    // native flags and failure behavior.
#ifdef MAP_NORESERVE
    if (result == MAP_FAILED && length >= ((size_t)1 << 30) &&
        protection == PROT_NONE && (flags & MAP_NORESERVE) == 0) {
        noReserveRetried = 1;
        result = nativeMmap(address, length, protection, flags | MAP_NORESERVE,
                            descriptor, offset);
    }
#endif
    if (result == MAP_FAILED && length >= ((size_t)1 << 30) &&
        protection == PROT_NONE && (flags & MAP_ANON) != 0 &&
        (flags & MAP_FIXED) == 0 && address == NULL) {
        machReservationRetried = 1;
        result = MosaicAllocateVirtualReservation(length);
    }
    if (length >= (size_t)1 << 30) {
        char message[224];
        int count = snprintf(message, sizeof(message),
                              "[MosaicSys] mmap huge len=%zu prot=0x%x flags=0x%x retry=%s result=%p errno=%d\n",
                              length, protection, flags,
                              machReservationRetried ? "mach-vm" :
                              (noReserveRetried ? "noreserve" : "none"),
                              result, result == MAP_FAILED ? errno : 0);
        if (count > 0) {
            (void)write(STDERR_FILENO, message,
                        (size_t)(count < (int)sizeof(message) ? count : (int)sizeof(message)));
        }
    }
    return result;
}


// The responsibility APIs are advisory process-accounting hooks. iOS does not
// expose their desktop implementation, so preserve their status-only contract.
__attribute__((used, visibility("default")))
int responsibility_get_pid_responsible_for_pid(pid_t pid, pid_t* responsiblePid) {
    if (responsiblePid != NULL) {
        *responsiblePid = pid;
    }
    return 0;
}

__attribute__((used, visibility("default")))
int responsibility_spawnattrs_setdisclaim(posix_spawnattr_t attributes, int disclaim) {
    (void)attributes;
    (void)disclaim;
    return 0;
}
