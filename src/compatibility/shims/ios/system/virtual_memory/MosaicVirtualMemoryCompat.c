/*
 * Mosaic — sparse virtual-memory compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: oversized guest reservations and Darwin VM interposition.
 * Changelog:
 * - 2026-08-28 — descend Mach submaps before selecting free cage gaps.
 * - 2026-08-28 — enumerate recursive Mach VM regions for valid cage placement.
 * - 2026-08-28 — added sparse Chromium cages and demand materialization.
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

// Chromium reserves oversized PROT_NONE cages during startup. Use a native
// contiguous mapping where possible, then fall back to sparse fence pages and
// materialize only the subranges the guest actually commits.
typedef void* (*MosaicNativeMmap)(void*, size_t, int, int, int, off_t);
typedef int (*MosaicNativeMunmap)(void*, size_t);
typedef int (*MosaicNativeMprotect)(void*, size_t, int);
typedef int (*MosaicNativeMadvise)(void*, size_t, int);

enum {
    MosaicReservationNone = 0,
    MosaicReservationPhysical = 1,
    MosaicReservationSparse = 2,
};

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

static void MosaicReleaseSparseFences(mach_port_t task,
                                      vm_address_t base,
                                      size_t mappedFenceCount,
                                      vm_size_t fenceStride) {
    for (size_t index = 0; index < mappedFenceCount; ++index) {
        vm_deallocate(task,
                      base + (vm_address_t)(index * (size_t)fenceStride),
                      vm_page_size);
    }
}

static bool MosaicTryCreateSparseAt(mach_port_t task,
                                    vm_address_t base,
                                    size_t fenceCount,
                                    vm_size_t fenceStride,
                                    kern_return_t* failureStatus) {
    size_t mappedFenceCount = 0;
    kern_return_t status = KERN_SUCCESS;
    for (size_t index = 0; index < fenceCount; ++index) {
        vm_address_t fenceAddress =
            base + (vm_address_t)(index * (size_t)fenceStride);
        const vm_address_t expectedAddress = fenceAddress;
        status = vm_allocate(task, &fenceAddress, vm_page_size, VM_FLAGS_FIXED);
        if (status == KERN_SUCCESS && fenceAddress != expectedAddress) {
            vm_deallocate(task, fenceAddress, vm_page_size);
            status = KERN_INVALID_ADDRESS;
        }
        if (status != KERN_SUCCESS) break;
        mappedFenceCount += 1;
        status = vm_protect(task, fenceAddress, vm_page_size,
                            FALSE, VM_PROT_NONE);
        if (status != KERN_SUCCESS) break;
    }

    if (status == KERN_SUCCESS && mappedFenceCount == fenceCount) {
        if (failureStatus != NULL) *failureStatus = KERN_SUCCESS;
        return true;
    }
    MosaicReleaseSparseFences(task, base, mappedFenceCount, fenceStride);
    if (failureStatus != NULL) *failureStatus = status;
    return false;
}

static void* MosaicCreateSparseVirtualReservation(void* hint,
                                                  size_t length,
                                                  kern_return_t* failureStatus) {
    mach_port_t task = mach_task_self();
    const vm_size_t fenceStride = (vm_size_t)1 << 30;
    vm_address_t base = 0;
    kern_return_t status = KERN_SUCCESS;
    const bool foundGap = MosaicFindFreeVirtualGap(task, hint, length,
                                                   fenceStride, &base, &status);

    const size_t fenceCount = (length + (size_t)fenceStride - 1) /
        (size_t)fenceStride;
    if (foundGap && MosaicTryCreateSparseAt(task, base, fenceCount,
                                            fenceStride, &status)) {
        return (void*)(uintptr_t)base;
    }

    // The region walker can be restricted by the iOS process sandbox. Ask
    // mmap for kernel-selected page addresses and use them as fresh probes;
    // only vm_allocate(VM_FLAGS_FIXED) is used to claim the final fences.
    static MosaicNativeMmap nativeMmap = NULL;
    static MosaicNativeMunmap nativeMunmap = NULL;
    if (nativeMmap == NULL) {
        nativeMmap = (MosaicNativeMmap)dlsym(RTLD_NEXT, "mmap");
        nativeMunmap = (MosaicNativeMunmap)dlsym(RTLD_NEXT, "munmap");
    }
    if (nativeMmap != NULL && nativeMunmap != NULL) {
        for (size_t attempt = 0; attempt < 64; ++attempt) {
            void* probe = nativeMmap(NULL, vm_page_size, PROT_NONE,
                                     MAP_PRIVATE | MAP_ANON, -1, 0);
            if (probe == MAP_FAILED) continue;
            const vm_address_t probeAddress = (vm_address_t)(uintptr_t)probe;
            (void)nativeMunmap(probe, vm_page_size);
            if (probeAddress > UINTPTR_MAX - length) continue;
            if (MosaicTryCreateSparseAt(task, probeAddress, fenceCount,
                                        fenceStride, &status)) {
                return (void*)(uintptr_t)probeAddress;
            }
        }
    }
    if (failureStatus != NULL) *failureStatus = status;
    return MAP_FAILED;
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

static void* mosaicPreparedReservations[2] = {MAP_FAILED, MAP_FAILED};
static int mosaicPreparedReservationKinds[2] = {
    MosaicReservationNone,
    MosaicReservationNone,
};
static void* mosaicSparseReservationBases[2] = {MAP_FAILED, MAP_FAILED};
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
    size_t sparseCount = 0;
    for (size_t index = 0; index < count; ++index) {
        void* reservation = MosaicAllocateVirtualReservation(
            hint, length, &failureStatus);
        int reservationKind = MosaicReservationPhysical;
        if (reservation == MAP_FAILED) {
            reservation = MosaicCreateSparseVirtualReservation(
                hint, length, &failureStatus);
            reservationKind = MosaicReservationSparse;
        }
        if (reservation == MAP_FAILED) {
            break;
        }
        mosaicPreparedReservationLength = length;
        const size_t slot = mosaicPreparedReservationCount++;
        mosaicPreparedReservations[slot] = reservation;
        mosaicPreparedReservationKinds[slot] = reservationKind;
        if (reservationKind == MosaicReservationSparse) {
            mosaicSparseReservationBases[slot] = reservation;
            sparseCount += 1;
        }
    }
    char message[192];
    int messageLength = snprintf(
        message,
        sizeof(message),
        "[MosaicSys] guest address space prepared=%zu sparse=%zu requested=%zu len=%zu mach=%d\n",
        mosaicPreparedReservationCount,
        sparseCount,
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

static void* MosaicTakePreparedReservation(size_t length, int* reservationKind) {
    if (length < ((size_t)1 << 30) || length != mosaicPreparedReservationLength) {
        return MAP_FAILED;
    }
    for (size_t index = 0; index < mosaicPreparedReservationCount; ++index) {
        void* reservation = __sync_lock_test_and_set(
            &mosaicPreparedReservations[index], MAP_FAILED);
        if (reservation != MAP_FAILED) {
            if (reservationKind != NULL) {
                *reservationKind = mosaicPreparedReservationKinds[index];
            }
            return reservation;
        }
    }
    return MAP_FAILED;
}

static bool MosaicRangeIsInsideSparseReservation(void* address, size_t length) {
    const uintptr_t start = (uintptr_t)address;
    if (length == 0 || start > UINTPTR_MAX - length) return false;
    const uintptr_t end = start + length;
    for (size_t index = 0; index < mosaicPreparedReservationCount; ++index) {
        if (mosaicSparseReservationBases[index] == MAP_FAILED) continue;
        const uintptr_t reservationStart =
            (uintptr_t)mosaicSparseReservationBases[index];
        if (reservationStart > UINTPTR_MAX - mosaicPreparedReservationLength) {
            continue;
        }
        const uintptr_t reservationEnd =
            reservationStart + mosaicPreparedReservationLength;
        if (start >= reservationStart && end <= reservationEnd) return true;
    }
    return false;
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
    int preparedReservationKind = MosaicReservationNone;
    void* result = MAP_FAILED;
    if (length >= ((size_t)1 << 30) && protection == PROT_NONE &&
        (flags & MAP_ANON) != 0 && (flags & MAP_FIXED) == 0) {
        result = MosaicTakePreparedReservation(length, &preparedReservationKind);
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
                              preparedReservationKind == MosaicReservationSparse
                                  ? "sparse" :
                              preparedReservationKind == MosaicReservationPhysical
                                  ? "prepared" :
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

__attribute__((visibility("default")))
int munmap(void* address, size_t length) {
    if (length == mosaicPreparedReservationLength) {
        for (size_t index = 0; index < mosaicPreparedReservationCount; ++index) {
            if (mosaicSparseReservationBases[index] == address) {
                return 0;
            }
        }
    }

    static MosaicNativeMunmap nativeMunmap = NULL;
    if (nativeMunmap == NULL) {
        nativeMunmap = (MosaicNativeMunmap)dlsym(RTLD_NEXT, "munmap");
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

    int result = nativeMprotect(address, length, protection);
    if (result == 0 || !MosaicRangeIsInsideSparseReservation(address, length)) {
        return result;
    }
    if (protection == PROT_NONE && length == mosaicPreparedReservationLength) {
        return 0;
    }
    if (length > ((size_t)256 << 20)) return result;

    static MosaicNativeMmap nativeMmap = NULL;
    if (nativeMmap == NULL) {
        nativeMmap = (MosaicNativeMmap)dlsym(RTLD_NEXT, "mmap");
    }
    if (nativeMmap == NULL) return result;
    void* mapping = nativeMmap(address,
                               length,
                               protection,
                               MAP_FIXED | MAP_PRIVATE | MAP_ANON,
                               -1,
                               0);
    return mapping == address ? 0 : -1;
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
    int result = nativeMadvise(address, length, advice);
    if (result != 0 && MosaicRangeIsInsideSparseReservation(address, length)) {
        return 0;
    }
    return result;
}
