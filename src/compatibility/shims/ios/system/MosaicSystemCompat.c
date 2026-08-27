/*
 * Mosaic — libSystem compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS system SDK compatibility shim.
 * Changelog:
 * - 2026-08-28 — locate free virtual-memory gaps before Chromium reservations.
 * - 2026-08-28 — search hinted virtual-address placements before random fallback.
 * - 2026-08-27 — moved into shared compatibility layer; added virtual CLI process bridge.
 */

#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/vm_region.h>
#include <dlfcn.h>
#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>
#include <spawn.h>
#include <stdio.h>

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <mosaic/process/CommandRuntimeC.h>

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
// during startup. iOS can reject one huge vm_allocate call even though the
// request is virtual-only. Build the same contiguous reservation from fixed
// adjacent chunks; later MAP_FIXED calls can replace those chunks normally.
typedef void* (*MosaicNativeMmap)(void*, size_t, int, int, int, off_t);

static bool MosaicTryAllocateVirtualReservation(mach_port_t task,
                                                vm_address_t requestedBase,
                                                size_t length,
                                                vm_size_t chunkSize,
                                                void** result,
                                                kern_return_t* failureStatus) {
    vm_address_t base = requestedBase;
    size_t mapped = 0;
    kern_return_t status = KERN_SUCCESS;

    while (mapped < length) {
        const vm_size_t chunk = (vm_size_t)((length - mapped) < chunkSize
            ? length - mapped : chunkSize);
        vm_address_t address = mapped == 0
            ? base : base + (vm_address_t)mapped;
        const vm_address_t expectedAddress = address;
        const int flags = (requestedBase == 0 && mapped == 0)
            ? VM_FLAGS_ANYWHERE : VM_FLAGS_FIXED;
        status = vm_allocate(task, &address, chunk, flags);
        if (status != KERN_SUCCESS ||
            (flags == VM_FLAGS_FIXED && address != expectedAddress)) {
            if (status == KERN_SUCCESS) {
                vm_deallocate(task, address, chunk);
                status = KERN_INVALID_ADDRESS;
            }
            break;
        }
        if (mapped == 0) {
            base = address;
        }
        mapped += (size_t)chunk;
        status = vm_protect(task, address, chunk, FALSE, VM_PROT_NONE);
        if (status != KERN_SUCCESS) {
            break;
        }
    }

    if (status == KERN_SUCCESS && mapped == length) {
        *result = (void*)(uintptr_t)base;
        return true;
    }

    for (size_t offset = 0; offset < mapped; offset += (size_t)chunkSize) {
        const vm_size_t chunk = (vm_size_t)((length - offset) < chunkSize
            ? length - offset : chunkSize);
        vm_deallocate(task, base + (vm_address_t)offset, chunk);
    }
    if (failureStatus != NULL) {
        *failureStatus = status;
    }
    return false;
}

static bool MosaicFindFreeVirtualGap(mach_port_t task,
                                     void* hint,
                                     size_t length,
                                     vm_size_t alignment,
                                     vm_address_t* result,
                                     kern_return_t* failureStatus) {
    const vm_address_t preferred = (vm_address_t)(uintptr_t)hint;
    const vm_address_t minimumAddress = (vm_address_t)1 << 32;
    vm_address_t cursor = minimumAddress;
    vm_address_t firstCandidate = 0;

    for (;;) {
        vm_address_t regionAddress = cursor;
        vm_size_t regionSize = 0;
        vm_region_basic_info_data_64_t regionInfo = {0};
        mach_msg_type_number_t regionInfoCount = VM_REGION_BASIC_INFO_COUNT_64;
        mach_port_t objectName = MACH_PORT_NULL;
        kern_return_t status = vm_region_64(
            task,
            &regionAddress,
            &regionSize,
            VM_REGION_BASIC_INFO_64,
            (vm_region_info_t)&regionInfo,
            &regionInfoCount,
            &objectName
        );
        if (objectName != MACH_PORT_NULL) {
            mach_port_deallocate(mach_task_self(), objectName);
        }
        if (status != KERN_SUCCESS) {
            if (status == KERN_INVALID_ADDRESS) {
                const vm_address_t alignedCursor =
                    (cursor + alignment - 1) & ~(alignment - 1);
                if (alignedCursor >= cursor &&
                    UINTPTR_MAX - alignedCursor >= length &&
                    firstCandidate == 0) {
                    firstCandidate = alignedCursor;
                }
            }
            if (status != KERN_INVALID_ADDRESS && failureStatus != NULL) {
                *failureStatus = status;
            }
            break;
        }
        if (regionAddress < cursor || regionSize == 0) {
            if (failureStatus != NULL) *failureStatus = KERN_INVALID_ADDRESS;
            break;
        }

        const vm_address_t gapEnd = regionAddress;
        const vm_address_t alignedCursor =
            (cursor + alignment - 1) & ~(alignment - 1);
        if (gapEnd > alignedCursor && gapEnd - alignedCursor >= length) {
            vm_address_t candidate = alignedCursor;
            const vm_address_t preferredCandidate =
                preferred & ~(alignment - 1);
            if (preferredCandidate >= alignedCursor &&
                preferredCandidate <= gapEnd - length) {
                candidate = preferredCandidate;
            }
            if (firstCandidate == 0) firstCandidate = candidate;
            if (candidate == preferredCandidate && preferred != 0) {
                *result = (vm_address_t)candidate;
                return true;
            }
        }

        if (regionAddress > UINTPTR_MAX - regionSize) {
            break;
        }
        cursor = regionAddress + regionSize;
    }

    if (firstCandidate != 0) {
        *result = firstCandidate;
        return true;
    }
    if (failureStatus != NULL && *failureStatus == KERN_SUCCESS) {
        *failureStatus = KERN_NO_SPACE;
    }
    return false;
}

static void* MosaicAllocateVirtualReservation(void* hint, size_t length,
                                              kern_return_t* lastFailure) {
    mach_port_t task = mach_task_self();
    const vm_size_t chunkSize = (vm_size_t)1 << 30;
    kern_return_t failureStatus = KERN_NO_SPACE;

    vm_address_t gapCandidate = 0;
    if (MosaicFindFreeVirtualGap(task, hint, length, chunkSize,
                                 &gapCandidate, &failureStatus)) {
        void* result = NULL;
        if (MosaicTryAllocateVirtualReservation(task, gapCandidate, length,
                                                 chunkSize, &result,
                                                 &failureStatus)) {
            return result;
        }
    }

    // Chromium supplies a preferred base. Try aligned placements around it
    // before asking the kernel for an arbitrary first chunk; this avoids the
    // common case where a random first chunk has no 32 GiB continuation.
    vm_address_t candidates[17] = {0};
    size_t candidateCount = 0;
    const uintptr_t alignment = (uintptr_t)chunkSize;
    const uintptr_t hintedBase = ((uintptr_t)hint) & ~(alignment - 1);
    if (hintedBase != 0) {
        candidates[candidateCount++] = (vm_address_t)hintedBase;
        for (size_t distance = 1; distance <= 8; ++distance) {
            const uintptr_t delta = (uintptr_t)length * distance;
            if (hintedBase > delta) {
                candidates[candidateCount++] = (vm_address_t)(hintedBase - delta);
            }
            if (hintedBase <= UINTPTR_MAX - delta && candidateCount < 17) {
                candidates[candidateCount++] = (vm_address_t)(hintedBase + delta);
            }
        }
    }
    for (size_t index = 0; index < candidateCount; ++index) {
        void* result = NULL;
        if (MosaicTryAllocateVirtualReservation(task, candidates[index], length,
                                                 chunkSize, &result, &failureStatus)) {
            return result;
        }
    }

    // Last resort: retain the previous anywhere allocation strategy.
    for (int attempt = 0; attempt < 8; ++attempt) {
        void* result = NULL;
        if (MosaicTryAllocateVirtualReservation(task, 0, length, chunkSize, &result,
                                                 &failureStatus)) {
            return result;
        }
    }

    errno = ENOMEM;
    if (lastFailure != NULL) {
        *lastFailure = failureStatus;
    }
    return MAP_FAILED;
}

// Reserve the large Chromium regions before loading the guest image. Loading
// a large framework first can fragment the process address space enough that
// the same reservation becomes impossible a few milliseconds later.
static void* mosaicPreparedReservations[2] = {MAP_FAILED, MAP_FAILED};
static size_t mosaicPreparedReservationCount = 0;
static size_t mosaicPreparedReservationLength = 0;

__attribute__((visibility("default")))
void mosaic_prepare_guest_address_space(void* hint, size_t length, size_t count) {
    if (length < ((size_t)1 << 30) || count == 0 ||
        mosaicPreparedReservationCount != 0) {
        return;
    }
    if (count > 2) count = 2;
    kern_return_t failureStatus = KERN_SUCCESS;
    for (size_t index = 0; index < count; ++index) {
        void* reservation = MosaicAllocateVirtualReservation(
            hint, length, &failureStatus);
        if (reservation == MAP_FAILED) {
            break;
        }
        mosaicPreparedReservationLength = length;
        mosaicPreparedReservations[mosaicPreparedReservationCount++] = reservation;
    }
    char message[192];
    int messageLength = snprintf(
        message,
        sizeof(message),
        "[MosaicSys] guest address space prepared=%zu requested=%zu len=%zu mach=%d\n",
        mosaicPreparedReservationCount,
        count,
        length,
        failureStatus
    );
    if (messageLength > 0) {
        (void)write(STDERR_FILENO, message,
                    (size_t)(messageLength < (int)sizeof(message)
                        ? messageLength : (int)sizeof(message)));
    }
}

static void* MosaicTakePreparedReservation(size_t length) {
    if (length < ((size_t)1 << 30) || length != mosaicPreparedReservationLength) {
        return MAP_FAILED;
    }
    for (size_t index = 0; index < mosaicPreparedReservationCount; ++index) {
        void* reservation = __sync_lock_test_and_set(
            &mosaicPreparedReservations[index], MAP_FAILED);
        if (reservation != MAP_FAILED) return reservation;
    }
    return MAP_FAILED;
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
    int preparedReservationUsed = 0;
    void* result = MAP_FAILED;
    if (length >= ((size_t)1 << 30) && protection == PROT_NONE &&
        (flags & MAP_ANON) != 0 && (flags & MAP_FIXED) == 0) {
        result = MosaicTakePreparedReservation(length);
        if (result != MAP_FAILED) preparedReservationUsed = 1;
    }
    if (result == MAP_FAILED) {
        result = nativeMmap(address, length, protection, flags, descriptor, offset);
    }
    int noReserveRetried = 0;
    int machReservationRetried = 0;
    kern_return_t machFailureStatus = KERN_SUCCESS;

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
        (flags & MAP_FIXED) == 0) {
        machReservationRetried = 1;
        result = MosaicAllocateVirtualReservation(address, length, &machFailureStatus);
    }
    if (length >= (size_t)1 << 30) {
        char message[256];
        int count = snprintf(message, sizeof(message),
                              "[MosaicSys] mmap huge hint=%p len=%zu prot=0x%x flags=0x%x retry=%s result=%p errno=%d mach=%d\n",
                              address, length, protection, flags,
                              preparedReservationUsed ? "prepared" :
                              (machReservationRetried ? "mach-vm" :
                              (noReserveRetried ? "noreserve" : "none")),
                              result, result == MAP_FAILED ? errno : 0,
                              machFailureStatus);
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

// Desktop applications often use these libc entry points as their entire
// terminal/process abstraction. Route them into Mosaic's bounded in-process
// CLI rather than letting libSystem attempt an iOS child process. Unknown
// commands remain unknown (status 127); the bridge never falls back to a host
// executable outside Mosaic's command provider model.
__attribute__((used, visibility("default")))
int system(const char* command) {
    return mosaic_command_system(command);
}

__attribute__((used, visibility("default")))
FILE* popen(const char* command, const char* mode) {
    return mosaic_command_popen(command, mode);
}

__attribute__((used, visibility("default")))
int pclose(FILE* stream) {
    return mosaic_command_pclose(stream);
}
