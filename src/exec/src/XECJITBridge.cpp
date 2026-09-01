/*
 * Mosaic — XEC JIT compatibility C bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Changelog:
 * - 2026-09-01: serialize runner lifecycle against concurrent bridge operations.
 */
#include <mosaic/exec/XECJITBridge.h>

#include <mosaic/exec/XECVirtualJIT.h>

#include <atomic>
#include <mutex>
#include <shared_mutex>
#include <string>

namespace {

std::atomic<bool> gActive{false};
std::shared_mutex gLifecycleMutex;
mosaic::exec::XECVirtualJITRegistry gRegistry;
thread_local std::string gLastError;

[[nodiscard]] mosaic::exec::XECGuestProtection protectionFromRaw(uint8_t raw) noexcept {
    using mosaic::exec::XECGuestProtection;
    XECGuestProtection protection = XECGuestProtection::None;
    if ((raw & MOSAIC_XEC_GUEST_PROT_READ) != 0)
        protection = protection | XECGuestProtection::Read;
    if ((raw & MOSAIC_XEC_GUEST_PROT_WRITE) != 0)
        protection = protection | XECGuestProtection::Write;
    if ((raw & MOSAIC_XEC_GUEST_PROT_EXEC) != 0)
        protection = protection | XECGuestProtection::Execute;
    return protection;
}

[[nodiscard]] uint8_t protectionToRaw(mosaic::exec::XECGuestProtection protection) noexcept {
    using mosaic::exec::XECGuestProtection;
    uint8_t raw = 0;
    if (mosaic::exec::hasProtection(protection, XECGuestProtection::Read))
        raw |= MOSAIC_XEC_GUEST_PROT_READ;
    if (mosaic::exec::hasProtection(protection, XECGuestProtection::Write))
        raw |= MOSAIC_XEC_GUEST_PROT_WRITE;
    if (mosaic::exec::hasProtection(protection, XECGuestProtection::Execute))
        raw |= MOSAIC_XEC_GUEST_PROT_EXEC;
    return raw;
}

void exportMutation(const mosaic::exec::XECVirtualJITMutation& source,
                    MosaicXECJITMutation* destination) noexcept {
    if (destination == nullptr) return;
    *destination = {
        .base = source.base,
        .length = source.length,
        .previous_generation = source.previousGeneration,
        .generation = source.generation,
    };
}

[[nodiscard]] bool ensureActiveLocked() {
    // Caller holds gLifecycleMutex in shared or exclusive mode. Keeping the
    // active check under that gate prevents an operation from racing past a
    // Deactivate()+clear() and repopulating the registry for a dead runner.
    if (gActive.load(std::memory_order_acquire)) return true;
    gLastError = "XEC JIT compatibility is inactive";
    return false;
}

}  // namespace

extern "C" int MosaicXECJITActivate(void) {
    std::unique_lock lifecycleLock(gLifecycleMutex);
    // Activation happens at a runner generation boundary, before guest threads
    // begin executing. Clear first, then publish active state with release
    // semantics so interposed calls cannot observe stale region metadata.
    gActive.store(false, std::memory_order_release);
    gRegistry.clear();
    gLastError.clear();
    gActive.store(true, std::memory_order_release);
    return 1;
}

extern "C" void MosaicXECJITDeactivate(void) {
    std::unique_lock lifecycleLock(gLifecycleMutex);
    gActive.store(false, std::memory_order_release);
    gRegistry.clear();
    gLastError.clear();
}

extern "C" int MosaicXECJITIsActive(void) {
    return gActive.load(std::memory_order_acquire) ? 1 : 0;
}

extern "C" int MosaicXECJITRegister(void* base,
                                     size_t length,
                                     uint8_t guestProtection,
                                     MosaicXECJITMutation* mutation) {
    std::shared_lock lifecycleLock(gLifecycleMutex);
    if (!ensureActiveLocked()) return 0;
    gLastError.clear();
    mosaic::exec::XECVirtualJITMutation nativeMutation;
    if (!gRegistry.registerRegion(reinterpret_cast<uintptr_t>(base), length,
                                  protectionFromRaw(guestProtection), nativeMutation,
                                  gLastError)) {
        return 0;
    }
    exportMutation(nativeMutation, mutation);
    return 1;
}

extern "C" int MosaicXECJITProtect(void* base,
                                    size_t length,
                                    uint8_t guestProtection,
                                    MosaicXECJITMutation* mutation) {
    std::shared_lock lifecycleLock(gLifecycleMutex);
    if (!ensureActiveLocked()) return 0;
    gLastError.clear();
    mosaic::exec::XECVirtualJITMutation nativeMutation;
    if (!gRegistry.protectRange(reinterpret_cast<uintptr_t>(base), length,
                                protectionFromRaw(guestProtection), nativeMutation,
                                gLastError)) {
        return 0;
    }
    exportMutation(nativeMutation, mutation);
    return 1;
}

extern "C" int MosaicXECJITMarkDirty(void* base,
                                      size_t length,
                                      MosaicXECJITMutation* mutation) {
    std::shared_lock lifecycleLock(gLifecycleMutex);
    if (!ensureActiveLocked()) return 0;
    gLastError.clear();
    mosaic::exec::XECVirtualJITMutation nativeMutation;
    if (!gRegistry.markDirty(reinterpret_cast<uintptr_t>(base), length,
                             nativeMutation, gLastError)) {
        return 0;
    }
    exportMutation(nativeMutation, mutation);
    return 1;
}

extern "C" int MosaicXECJITUnregister(void* base, size_t length) {
    std::shared_lock lifecycleLock(gLifecycleMutex);
    if (!ensureActiveLocked()) return 0;
    gLastError.clear();
    return gRegistry.unregisterRange(reinterpret_cast<uintptr_t>(base), length,
                                     gLastError) ? 1 : 0;
}

extern "C" int MosaicXECJITLookup(const void* address, MosaicXECJITRegion* region) {
    std::shared_lock lifecycleLock(gLifecycleMutex);
    if (!ensureActiveLocked() || address == nullptr || region == nullptr) return 0;
    const auto found = gRegistry.lookup(reinterpret_cast<uintptr_t>(address));
    if (!found.has_value()) return 0;
    *region = {
        .base = found->base,
        .length = found->length,
        .guest_protection = protectionToRaw(found->guestProtection),
        .generation = found->generation,
    };
    return 1;
}

extern "C" uint8_t MosaicXECJITHostProtection(uint8_t guestProtection) {
    uint8_t host = guestProtection &
        static_cast<uint8_t>(MOSAIC_XEC_GUEST_PROT_READ | MOSAIC_XEC_GUEST_PROT_WRITE);
    if ((guestProtection & MOSAIC_XEC_GUEST_PROT_EXEC) != 0)
        host |= MOSAIC_XEC_GUEST_PROT_READ;
    return host;
}

extern "C" const char* MosaicXECJITLastError(void) {
    return gLastError.c_str();
}
