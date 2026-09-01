/*
 * Mosaic — experimental Android ELF constructor bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Executes relocated DT_INIT and DT_INIT_ARRAY constructors through
 *         Mosaic's native call gate in dependency-first namespace order.
 * Changelog:
 * - 2026-09-01: make post-entry constructor failure terminal to prevent re-execution.
 * - 2026-09-01: initial one-shot constructor lifecycle implementation.
 */
#include <mosaic/android/AndroidNativeInitializers.h>

#include <cstring>
#include <limits>
#include <span>
#include <vector>

namespace mosaic::android {
namespace {

constexpr uint32_t kProgramFlagExecute = 0x1;
constexpr uint64_t kIgnoredInitArraySentinel = std::numeric_limits<uint64_t>::max();

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) noexcept {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

core::Status runtimeAddressForVirtual(const AndroidNativeLoadedLibrary& loaded,
                                      uint64_t virtualAddress,
                                      uint64_t& outAddress) {
    outAddress = 0;
    if (addWouldOverflow(loaded.loadBias, virtualAddress)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android initializer address overflows library load bias");
    }
    outAddress = loaded.loadBias + virtualAddress;
    return core::Status::ok();
}

bool executableVirtualAddress(const AndroidNativeLibraryPlan& plan,
                              uint64_t virtualAddress) noexcept {
    for (const auto& segment : plan.elf.loadSegments) {
        if ((segment.flags & kProgramFlagExecute) == 0 || segment.memorySize == 0 ||
            virtualAddress < segment.virtualAddress) {
            continue;
        }
        const uint64_t delta = virtualAddress - segment.virtualAddress;
        if (delta < segment.memorySize) return true;
    }
    return false;
}

bool executableRuntimeAddress(const AndroidNativeLoadedNamespace& loaded,
                              uint64_t runtimeAddress) noexcept {
    for (const auto& library : loaded.libraries) {
        if (library.planLibraryIndex >= loaded.plan.libraries.size()) continue;
        if (runtimeAddress < library.loadBias) continue;
        const uint64_t virtualAddress = runtimeAddress - library.loadBias;
        if (executableVirtualAddress(loaded.plan.libraries[library.planLibraryIndex],
                                     virtualAddress)) {
            return true;
        }
    }
    return false;
}

core::Status imagePointerForVirtual(AndroidNativeLoadedLibrary& loaded,
                                    uint64_t virtualAddress,
                                    uint64_t byteCount,
                                    uint8_t*& out) {
    out = nullptr;
    if (virtualAddress < loaded.layout.imageStart) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android initializer table precedes materialized image");
    }
    const uint64_t delta = virtualAddress - loaded.layout.imageStart;
    if (delta > loaded.imageBytes.size() ||
        byteCount > static_cast<uint64_t>(loaded.imageBytes.size()) - delta) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android initializer table exceeds materialized image");
    }
    out = loaded.imageBytes.data() + static_cast<size_t>(delta);
    return core::Status::ok();
}

uint64_t read64(const uint8_t* bytes) noexcept {
    uint64_t value = 0;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

core::Status callInitializer(AndroidNativeLoadedNamespace& loaded,
                             uint64_t runtimeAddress,
                             AndroidNativeCallGate& callGate) {
    if (!executableRuntimeAddress(loaded, runtimeAddress)) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android initializer target is outside executable PT_LOAD memory");
    }
    return callGate.callVoid(runtimeAddress, {});
}

core::Status initializeLibrary(AndroidNativeLoadedNamespace& loaded,
                               size_t libraryIndex,
                               AndroidNativeCallGate& callGate,
                               AndroidNativeInitializerReport& out) {
    if (libraryIndex >= loaded.libraries.size() ||
        libraryIndex >= loaded.plan.libraries.size()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android initializer load-group index is outside namespace");
    }

    auto& library = loaded.libraries[libraryIndex];
    const auto& plan = loaded.plan.libraries[libraryIndex];
    if (library.planLibraryIndex != libraryIndex) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android loaded library order differs from link plan");
    }
    if (!library.relocated) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android library constructors cannot run before relocation");
    }
    if (library.initialized) {
        ++out.alreadyInitialized;
        return core::Status::ok();
    }
    if (library.initializationFailed) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android library constructor execution previously failed");
    }

    bool enteredGuestCode = false;
    if (plan.elf.dynamic.hasInit) {
        if (!executableVirtualAddress(plan, plan.elf.dynamic.initVirtualAddress)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android DT_INIT does not point into executable PT_LOAD memory");
        }
        uint64_t address = 0;
        auto status = runtimeAddressForVirtual(library,
                                               plan.elf.dynamic.initVirtualAddress,
                                               address);
        if (!status) return status;
        enteredGuestCode = true;
        status = callInitializer(loaded, address, callGate);
        if (!status) {
            library.initializationFailed = true;
            return status;
        }
        ++out.initFunctionsCalled;
    }

    if (plan.elf.dynamic.hasInitArray) {
        const uint64_t size = plan.elf.dynamic.initArraySize;
        if (size == 0 || (size % sizeof(uint64_t)) != 0) {
            if (enteredGuestCode) library.initializationFailed = true;
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android DT_INIT_ARRAY size is not a non-empty pointer array");
        }
        uint8_t* table = nullptr;
        auto status = imagePointerForVirtual(library,
                                             plan.elf.dynamic.initArrayVirtualAddress,
                                             size,
                                             table);
        if (!status) {
            if (enteredGuestCode) library.initializationFailed = true;
            return status;
        }

        const uint64_t count = size / sizeof(uint64_t);
        for (uint64_t index = 0; index < count; ++index) {
            const uint64_t address = read64(table + index * sizeof(uint64_t));
            if (address == 0 || address == kIgnoredInitArraySentinel) {
                ++out.initArrayEntriesSkipped;
                continue;
            }
            enteredGuestCode = true;
            status = callInitializer(loaded, address, callGate);
            if (!status) {
                library.initializationFailed = true;
                return status;
            }
            ++out.initArrayFunctionsCalled;
        }
    }

    library.initialized = true;
    ++out.librariesInitialized;
    return core::Status::ok();
}

}  // namespace

core::Status initializeAndroidNativeNamespace(
    AndroidNativeLoadedNamespace& loaded,
    AndroidNativeCallGate& callGate,
    AndroidNativeInitializerReport& out) {
    out = {};
    if (loaded.plan.libraries.size() != loaded.libraries.size()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android loaded namespace does not match link plan size");
    }
    if (loaded.plan.loadGroups.empty() && !loaded.libraries.empty()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android loaded namespace has no dependency load groups");
    }

    std::vector<bool> visited(loaded.libraries.size(), false);
    for (const auto& group : loaded.plan.loadGroups) {
        if (group.libraryIndices.empty()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Android native load plan contains an empty initializer group");
        }
        for (const size_t libraryIndex : group.libraryIndices) {
            if (libraryIndex >= visited.size() || visited[libraryIndex]) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "Android native initializer plan duplicates a library");
            }
            visited[libraryIndex] = true;
            auto status = initializeLibrary(loaded, libraryIndex, callGate, out);
            if (!status) return status;
        }
    }

    for (const bool seen : visited) {
        if (!seen) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Android native initializer plan omits a loaded library");
        }
    }
    return core::Status::ok();
}

}  // namespace mosaic::android
