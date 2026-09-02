/*
 * Mosaic — native virtual-memory compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: oversized guest reservations and Darwin VM interposition.
 * Changelog:
 * - 2026-09-02 — stitch oversized reservations from fixed chunks in validated windows.
 * - 2026-08-28 — removed unsafe sparse cages and retained native mappings.
 * - 2026-08-28 — descend Mach submaps before selecting free cage gaps.
 * - 2026-08-28 — enumerate recursive Mach VM regions for valid cage placement.
 */

#include <mach/mach.h>
#include <mach/vm_region.h>
#include <dlfcn.h>
#include <errno.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdio.h>

#include <stdint.h>
#include <stdbool.h>

// Chromium reserves oversized PROT_NONE cages during startup. The address
// range must be genuinely contiguous: fence pages are not a valid substitute
// because V8 allocates fixed subspaces inside the reservation.
typedef void* (*MosaicNativeMmap)(void*, size_t, int, int, int, off_t);
typedef int (*MosaicNativeMunmap)(void*, size_t);
typedef int (*MosaicNativeMprotect)(void*, size_t, int);
typedef int (*MosaicNativeMadvise)(void*, size_t, int);

// Darwin exposes the syscall wrappers below as private, non-interposable
// symbols. Resolve them first so a compatibility mmap never calls itself via
// RTLD_NEXT while it is building or releasing a contiguous reservation.
extern void* __mmap(void*, size_t, int, int, int, off_t) __attribute__((weak_import));
extern int __munmap(void*, size_t) __attribute__((weak_import));

static MosaicNativeMmap MosaicResolveNativeMmap(void) {
    if (__mmap != NULL) return __mmap;
    return (MosaicNativeMmap)dlsym(RTLD_NEXT, "mmap");
}

static MosaicNativeMunmap MosaicResolveNativeMunmap(void) {
    if (__munmap != NULL) return __munmap;
    return (MosaicNativeMunmap)dlsym(RTLD_NEXT, "munmap");
}

static const size_t MosaicMinimumReservationLength = (size_t)1 << 30;
static const size_t MosaicMaximumFallbackLength = (size_t)32 << 30;
static const size_t MosaicNativeReservationChunkLength = (size_t)256 << 20;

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
        const vm_size_t chunk = (vm_size_t)((mapped - offset) < chunkSize
            ? mapped - offset : chunkSize);
        vm_deallocate(task, base + (vm_address_t)offset, chunk);
    }
    if (failureStatus != NULL) {
        *failureStatus = status;
    }
    return false;
}

static bool MosaicTryAllocateWholeVirtualReservation(mach_port_t task,
                                                     vm_address_t requestedBase,
                                                     size_t length,
                                                     void** result,
                                                     kern_return_t* failureStatus) {
    vm_address_t address = requestedBase;
    const int flags = requestedBase == 0 ? VM_FLAGS_ANYWHERE : VM_FLAGS_FIXED;
    kern_return_t status = vm_allocate(task, &address, (vm_size_t)length, flags);
    if (status == KERN_SUCCESS) {
        status = vm_protect(task, address, (vm_size_t)length,
                            FALSE, VM_PROT_NONE);
    }
    if (status == KERN_SUCCESS) {
        *result = (void*)(uintptr_t)address;
        return true;
    }
    if (address != requestedBase && requestedBase == 0) {
        vm_deallocate(task, address, (vm_size_t)length);
    }
    if (failureStatus != NULL) *failureStatus = status;
    return false;
}

// MAP_FIXED silently replaces any existing mapping, so a fixed chunk placed
// over a live guest region (thread stacks, images, shims) turns it PROT_NONE
// and crashes the guest later with KERN_PROTECTION_FAILURE. Every fixed
// placement must therefore prove the target range is unmapped first.
static bool MosaicRangeIsUnmapped(mach_port_t task, vm_address_t address,
                                  size_t length) {
    vm_address_t regionAddress = address;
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
    if (status == KERN_INVALID_ADDRESS) {
        // No region exists at or after the address: the range is free.
        return true;
    }
    if (status != KERN_SUCCESS) {
        return false;
    }
    if (objectName != MACH_PORT_NULL) {
        mach_port_deallocate(mach_task_self(), objectName);
    }
    // The next region starts at or inside our range: something is mapped there.
    return regionAddress >= address + (vm_address_t)length;
}

// iOS refuses oversized single anonymous mappings even when the address
// space has terabytes free. Guests (Chromium PartitionAlloc pools) require a
// genuinely contiguous PROT_NONE range, so build it deterministically: pick a
// pre-validated free window and stitch it from fixed sub-mappings. Every
// chunk stays well below any kernel single-mapping cap while the combined
// range remains one contiguous reservation guests can commit inside.
static bool MosaicTryStitchedReservation(
    MosaicNativeMmap nativeMmap,
    MosaicNativeMunmap nativeMunmap,
    void* hint,
    size_t length,
    size_t chunkSize,
    void** result) {
    if (nativeMmap == NULL || nativeMunmap == NULL || length == 0 ||
        chunkSize == 0 || (length % chunkSize) != 0) {
        return false;
    }
    const vm_address_t minimumWindow = (vm_address_t)1 << 33;   // 8 GiB
    const vm_address_t maximumWindow = (vm_address_t)1 << 40;   // 1 TiB
    const mach_port_t task = mach_task_self();
    const uintptr_t hintBase = (uintptr_t)hint & ~((uintptr_t)length - 1);

    for (int pass = 0; pass < 2; ++pass) {
        const vm_address_t alignment = pass == 0
            ? (vm_address_t)length            // pool-aligned windows first
            : (vm_address_t)1 << 30;          // then any 1 GiB-aligned window
        vm_address_t base = pass == 0
            ? minimumWindow
            : minimumWindow + (vm_address_t)chunkSize;
        if (pass == 0 && hintBase >= minimumWindow &&
            hintBase <= maximumWindow - length) {
            const vm_address_t hinted = (vm_address_t)hintBase;
            if (MosaicRangeIsUnmapped(task, hinted, length)) {
                base = hinted;  // try the guest's own preference first
            }
        }
        while (base <= maximumWindow - length) {
            if (!MosaicRangeIsUnmapped(task, base, length)) {
                base += alignment;
                continue;
            }
            size_t mapped = 0;
            bool failed = false;
            while (mapped < length) {
                const size_t chunk = (length - mapped) < chunkSize
                    ? length - mapped : chunkSize;
                void* mapping = nativeMmap(
                    (void*)(uintptr_t)(base + (vm_address_t)mapped),
                    chunk,
                    PROT_NONE,
                    MAP_PRIVATE | MAP_ANON | MAP_FIXED,
                    -1,
                    0
                );
                if (mapping == MAP_FAILED ||
                    mapping != (void*)(uintptr_t)(base + (vm_address_t)mapped)) {
                    if (mapping != MAP_FAILED) {
                        (void)nativeMunmap(mapping, chunk);
                    }
                    failed = true;
                    break;
                }
                mapped += chunk;
            }
            if (!failed) {
                *result = (void*)(uintptr_t)base;
                return true;
            }
            for (size_t offset = 0; offset < mapped; ) {
                const size_t chunk = (mapped - offset) < chunkSize
                    ? mapped - offset : chunkSize;
                (void)nativeMunmap((void*)(uintptr_t)(base + (vm_address_t)offset),
                                   chunk);
                offset += chunk;
            }
            base += alignment;
        }
    }
    return false;
}

static bool MosaicTryNativeContiguousReservation(
    MosaicNativeMmap nativeMmap,
    MosaicNativeMunmap nativeMunmap,
    void* hint,
    size_t length,
    size_t chunkSize,
    void** result) {
    if (nativeMmap == NULL || nativeMunmap == NULL || length == 0) {
        return false;
    }

    int mappingFlags = MAP_PRIVATE | MAP_ANON;
#ifdef MAP_NORESERVE
    mappingFlags |= MAP_NORESERVE;
#endif

    // A whole 32 GiB mmap can fail even when the kernel can still create the
    // same genuinely contiguous range as smaller no-reserve VM regions. The
    // first chunk may use the guest hint; retry without it if Darwin rejects
    // that placement. Every following chunk is fixed immediately after the
    // previous one and is released on any gap or mapping failure.
    void* firstHints[2] = {hint, NULL};
    const size_t attemptCount = hint == NULL ? 1 : 2;
    for (size_t attempt = 0; attempt < attemptCount; ++attempt) {
        vm_address_t base = 0;
        size_t mapped = 0;
        bool failed = false;

        while (mapped < length) {
            const size_t chunk = (length - mapped) < chunkSize
                ? length - mapped : chunkSize;
            void* requested = mapped == 0
                ? firstHints[attempt]
                : (void*)(uintptr_t)(base + (vm_address_t)mapped);
            if (mapped != 0 &&
                !MosaicRangeIsUnmapped(mach_task_self(),
                                       (vm_address_t)(uintptr_t)requested,
                                       chunk)) {
                failed = true;
                break;
            }
            const int flags = mappingFlags | (mapped == 0 ? 0 : MAP_FIXED);
            void* mapping = nativeMmap(requested, chunk, PROT_NONE,
                                       flags, -1, 0);
            if (mapping == MAP_FAILED ||
                (mapped != 0 && mapping != requested)) {
                if (mapping != MAP_FAILED && mapped != 0) {
                    (void)nativeMunmap(mapping, chunk);
                }
                failed = true;
                break;
            }
            if (mapped == 0) {
                base = (vm_address_t)(uintptr_t)mapping;
            }
            mapped += chunk;
        }

        if (!failed && mapped == length) {
            *result = (void*)(uintptr_t)base;
            return true;
        }

        for (size_t offset = 0; offset < mapped; ) {
            const size_t chunk = (mapped - offset) < chunkSize
                ? mapped - offset : chunkSize;
            (void)nativeMunmap(
                (void*)(uintptr_t)(base + (vm_address_t)offset), chunk);
            offset += chunk;
        }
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
        vm_region_submap_info_data_64_t regionInfo = {0};
        mach_msg_type_number_t regionInfoCount = VM_REGION_SUBMAP_INFO_COUNT_64;
        natural_t nestingDepth = 0;
        kern_return_t status = KERN_SUCCESS;
        do {
            regionInfo = (vm_region_submap_info_data_64_t){0};
            regionInfoCount = VM_REGION_SUBMAP_INFO_COUNT_64;
            status = vm_region_recurse_64(
                task,
                &regionAddress,
                &regionSize,
                &nestingDepth,
                (vm_region_recurse_info_t)&regionInfo,
                &regionInfoCount
            );
            if (status != KERN_SUCCESS || !regionInfo.is_submap) break;
            nestingDepth += 1;
        } while (nestingDepth < 32);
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
        if (regionSize == 0 || regionAddress > UINTPTR_MAX - regionSize) {
            if (failureStatus != NULL) *failureStatus = KERN_INVALID_ADDRESS;
            break;
        }

        const vm_address_t regionEnd = regionAddress + regionSize;
        if (regionEnd <= cursor) {
            if (failureStatus != NULL) *failureStatus = KERN_INVALID_ADDRESS;
            break;
        }
        if (regionAddress > cursor) {
            const vm_address_t gapEnd = regionAddress;
            const vm_address_t alignedCursor =
                (cursor + alignment - 1) & ~(alignment - 1);
            if (alignedCursor >= cursor && gapEnd > alignedCursor &&
                gapEnd - alignedCursor >= length) {
                vm_address_t candidate = alignedCursor;
                const vm_address_t preferredCandidate =
                    preferred & ~(alignment - 1);
                if (preferredCandidate >= alignedCursor &&
                    preferredCandidate <= gapEnd - length) {
                    candidate = preferredCandidate;
                }
                if (firstCandidate == 0) firstCandidate = candidate;
                if (candidate == preferredCandidate && preferred != 0) {
                    *result = candidate;
                    return true;
                }
            }
        }
        cursor = regionEnd;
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

static void MosaicLogReservationFailure(const char* stage, void* hint,
                                        size_t length, kern_return_t status,
                                        vm_address_t candidate) {
    char message[192];
    const int count = snprintf(
        message, sizeof(message),
        "[MosaicSys] reservation %s failed hint=%p len=%zu status=%d candidate=0x%llx\n",
        stage, hint, length, status,
        (unsigned long long)(uintptr_t)candidate);
    if (count > 0) {
        (void)write(STDERR_FILENO, message,
                    (size_t)(count < (int)sizeof(message) ? count
                                                          : (int)sizeof(message)));
    }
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
        if (MosaicTryAllocateWholeVirtualReservation(task, gapCandidate, length,
                                                     &result, &failureStatus)) {
            return result;
        }
        if (MosaicTryAllocateVirtualReservation(task, gapCandidate, length,
                                                 chunkSize, &result,
                                                 &failureStatus)) {
            return result;
        }
    } else {
        MosaicLogReservationFailure("gap-search", hint, length, failureStatus,
                                    gapCandidate);
    }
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
    // The mapped scan above only proves contiguity by luck: the first chunk
    // is placed anywhere, so subsequent fixed chunks rarely line up with a
    // 32 GiB continuation. Prefer a deterministic, pre-validated window via
    // MosaicTryStitchedReservation before falling back to these attempts.
    for (int attempt = 0; attempt < 8; ++attempt) {
        void* result = NULL;
        if (MosaicTryAllocateWholeVirtualReservation(task, 0, length,
                                                     &result, &failureStatus)) {
            return result;
        }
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

__attribute__((visibility("default")))
void* mmap(void* address, size_t length, int protection, int flags,
           int descriptor, off_t offset) {
    static MosaicNativeMmap nativeMmap = NULL;
    static MosaicNativeMunmap nativeMunmap = NULL;
    if (nativeMmap == NULL) {
        nativeMmap = MosaicResolveNativeMmap();
        nativeMunmap = MosaicResolveNativeMunmap();
    }
    if (nativeMmap == NULL) {
        errno = ENOSYS;
        return MAP_FAILED;
    }
    void* result = MAP_FAILED;
    result = nativeMmap(address, length, protection, flags, descriptor, offset);
    int noReserveRetried = 0;
    int nativeChunkRetried = 0;
    int stitchedRetried = 0;
    int machReservationRetried = 0;
    kern_return_t machFailureStatus = KERN_SUCCESS;

    // Preserve Darwin's normal mmap behavior. Only retry an oversized,
    // anonymous, inaccessible reservation with a real contiguous Mach VM
    // allocation; ordinary mappings must never be redirected here.
#ifdef MAP_NORESERVE
    if (result == MAP_FAILED && length >= MosaicMinimumReservationLength &&
        protection == PROT_NONE && (flags & MAP_NORESERVE) == 0) {
        noReserveRetried = 1;
        result = nativeMmap(address, length, protection, flags | MAP_NORESERVE,
                            descriptor, offset);
    }
#endif
    if (result == MAP_FAILED && length >= MosaicMinimumReservationLength &&
        length <= MosaicMaximumFallbackLength &&
        protection == PROT_NONE && (flags & MAP_ANON) != 0 &&
        (flags & MAP_FIXED) == 0 && nativeMunmap != NULL) {
        stitchedRetried = 1;
        (void)MosaicTryStitchedReservation(
            nativeMmap,
            nativeMunmap,
            address,
            length,
            MosaicNativeReservationChunkLength,
            &result
        );
    }
    if (result == MAP_FAILED && length >= MosaicMinimumReservationLength &&
        length <= MosaicMaximumFallbackLength &&
        protection == PROT_NONE && (flags & MAP_ANON) != 0 &&
        (flags & MAP_FIXED) == 0 && nativeMunmap != NULL) {
        nativeChunkRetried = 1;
        (void)MosaicTryNativeContiguousReservation(
            nativeMmap,
            nativeMunmap,
            address,
            length,
            MosaicNativeReservationChunkLength,
            &result
        );
    }
    if (result == MAP_FAILED && length >= MosaicMinimumReservationLength &&
        length <= MosaicMaximumFallbackLength &&
        protection == PROT_NONE && (flags & MAP_ANON) != 0 &&
        (flags & MAP_FIXED) == 0) {
        machReservationRetried = 1;
        result = MosaicAllocateVirtualReservation(address, length, &machFailureStatus);
    }
    if (length >= MosaicMinimumReservationLength) {
        char message[256];
        int count = snprintf(message, sizeof(message),
                              "[MosaicSys] mmap huge hint=%p len=%zu prot=0x%x flags=0x%x retry=%s result=%p errno=%d mach=%d\n",
                              address, length, protection, flags,
                              (machReservationRetried ? "mach-vm" :
                              (nativeChunkRetried ? "native-chunks" :
                              (stitchedRetried ? "stitched" :
                              (noReserveRetried ? "noreserve" : "none")))),
                              result, result == MAP_FAILED ? errno : 0,
                              machFailureStatus);
        if (count > 0) {
            (void)write(STDERR_FILENO, message,
                        (size_t)(count < (int)sizeof(message) ? count : (int)sizeof(message)));
        }
    }
    return result;
}

__attribute__((visibility("default")))
int munmap(void* address, size_t length) {
    static MosaicNativeMunmap nativeMunmap = NULL;
    if (nativeMunmap == NULL) {
        nativeMunmap = MosaicResolveNativeMunmap();
    }
    if (nativeMunmap == NULL) {
        errno = ENOSYS;
        return -1;
    }
    return nativeMunmap(address, length);
}

__attribute__((visibility("default")))
int mprotect(void* address, size_t length, int protection) {
    static MosaicNativeMprotect nativeMprotect = NULL;
    if (nativeMprotect == NULL) {
        nativeMprotect = (MosaicNativeMprotect)dlsym(RTLD_NEXT, "mprotect");
    }
    if (nativeMprotect == NULL) {
        errno = ENOSYS;
        return -1;
    }

    return nativeMprotect(address, length, protection);
}

__attribute__((visibility("default")))
int madvise(void* address, size_t length, int advice) {
    static MosaicNativeMadvise nativeMadvise = NULL;
    if (nativeMadvise == NULL) {
        nativeMadvise = (MosaicNativeMadvise)dlsym(RTLD_NEXT, "madvise");
    }
    if (nativeMadvise == NULL) {
        errno = ENOSYS;
        return -1;
    }
    return nativeMadvise(address, length, advice);
}
