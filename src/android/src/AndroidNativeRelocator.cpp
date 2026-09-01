/*
 * Mosaic — experimental Android native relocation application.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Applies bounded AArch64 dynamic relocations after dependency-scoped
 *         symbol resolution. No TLS, COPY or IFUNC execution occurs here.
 * Changelog:
 * - 2026-09-01: keep unsigned ELF symbol values out of signed-addend arithmetic.
 * - 2026-09-01: initial RELATIVE/ABS64/GLOB_DAT/JUMP_SLOT application tier.
 */
#include <mosaic/android/AndroidNativeRelocator.h>

#include <bit>
#include <cstring>
#include <limits>

namespace mosaic::android {
namespace {

uint64_t read64(const uint8_t* p) {
    uint64_t value = 0;
    std::memcpy(&value, p, sizeof(value));
    return value;
}

void write64(uint8_t* p, uint64_t value) {
    std::memcpy(p, &value, sizeof(value));
}

bool addUnsigned(uint64_t lhs, uint64_t rhs, uint64_t& out) {
    if (rhs > std::numeric_limits<uint64_t>::max() - lhs) return false;
    out = lhs + rhs;
    return true;
}

bool addSigned(uint64_t base, int64_t addend, uint64_t& out) {
    if (addend >= 0) {
        return addUnsigned(base, static_cast<uint64_t>(addend), out);
    }
    const uint64_t magnitude = static_cast<uint64_t>(-(addend + 1)) + 1u;
    if (magnitude > base) return false;
    out = base - magnitude;
    return true;
}

core::Status targetPointer(const AndroidNativeWritableImageView& image,
                           uint64_t virtualAddress,
                           uint8_t*& out) {
    out = nullptr;
    if (virtualAddress < image.imageVirtualStart) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android relocation target precedes mapped image");
    }
    const uint64_t delta = virtualAddress - image.imageVirtualStart;
    if (delta > image.memory.size() || sizeof(uint64_t) > image.memory.size() - delta) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android relocation target exceeds mapped image");
    }
    out = image.memory.data() + delta;
    return core::Status::ok();
}

const AndroidNativeLibraryImageView* findSourceImage(
    std::span<const AndroidNativeLibraryImageView> images,
    size_t planLibraryIndex) {
    const AndroidNativeLibraryImageView* found = nullptr;
    for (const auto& image : images) {
        if (image.planLibraryIndex != planLibraryIndex) continue;
        if (found != nullptr) return nullptr;
        found = &image;
    }
    return found;
}

core::Status resolveReference(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibraryImageView> symbolImages,
    const AndroidNativeWritableImageView& target,
    uint32_t symbolIndex,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    uint64_t& outAddress,
    bool& outWeakUnresolved) {
    outAddress = 0;
    outWeakUnresolved = false;
    if (symbolIndex == 0) return core::Status::ok();
    if (target.planLibraryIndex >= plan.libraries.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android relocation consumer index is outside link plan");
    }

    const auto* source = findSourceImage(symbolImages, target.planLibraryIndex);
    if (source == nullptr) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android relocation consumer source image is missing or duplicated");
    }

    AndroidElfDynamicSymbol reference;
    auto status = readAndroidElfDynamicSymbol(source->bytes,
                                              plan.libraries[target.planLibraryIndex].elf,
                                              symbolIndex,
                                              reference);
    if (!status) return status;

    const uint8_t visibility = reference.visibility & 0x3u;
    const bool bindsLocally = !reference.undefined() &&
        (reference.binding == 0 || visibility == 1 || visibility == 2 || visibility == 3);
    if (bindsLocally) {
        if (!addUnsigned(target.loadBias, reference.value, outAddress)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android local symbol address overflows load bias");
        }
        return core::Status::ok();
    }

    AndroidNativeResolvedSymbol resolved;
    status = resolveAndroidNativeSymbol(plan, symbolImages, target.planLibraryIndex,
                                        reference.name, platformResolver, resolved);
    if (status) {
        outAddress = resolved.address;
        return core::Status::ok();
    }
    if (status.code == core::StatusCode::NotFound && reference.weak()) {
        outWeakUnresolved = true;
        outAddress = 0;
        return core::Status::ok();
    }
    return status;
}

}  // namespace

core::Status applyAndroidNativeRelocations(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibraryImageView> symbolImages,
    const AndroidNativeWritableImageView& target,
    const AndroidNativeRelocationSet& relocations,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeRelocationReport& out) {
    out = {};
    if (target.planLibraryIndex >= plan.libraries.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android relocation target references invalid plan library");
    }
    if (!relocations.readyToApply()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android relocation set contains unsupported AArch64 relocation types");
    }

    for (const auto& relocation : relocations.relocations) {
        if (relocation.type == kAArch64RelocationNone) {
            ++out.skippedNone;
            continue;
        }
        if (!isSupportedAndroidAArch64Relocation(relocation.type)) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Android relocation type is outside native application tier");
        }

        uint8_t* destination = nullptr;
        auto status = targetPointer(target, relocation.offset, destination);
        if (!status) return status;

        int64_t addend = relocation.addend;
        if (!relocation.hasExplicitAddend) {
            addend = std::bit_cast<int64_t>(read64(destination));
        }

        uint64_t value = 0;
        if (relocation.type == kAArch64RelocationRelative) {
            if (!addSigned(target.loadBias, addend, value)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android RELATIVE relocation address overflows");
            }
        } else if (relocation.type == kAArch64RelocationAbs64 ||
                   relocation.type == kAArch64RelocationGlobDat ||
                   relocation.type == kAArch64RelocationJumpSlot) {
            uint64_t symbolAddress = 0;
            bool weakUnresolved = false;
            status = resolveReference(plan, symbolImages, target,
                                      relocation.symbolIndex, platformResolver,
                                      symbolAddress, weakUnresolved);
            if (!status) return status;
            if (weakUnresolved) ++out.weakUnresolved;
            if (!addSigned(symbolAddress, addend, value)) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android symbol relocation address overflows");
            }
        } else {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Android relocation unexpectedly reached unsupported applicator path");
        }

        write64(destination, value);
        ++out.applied;
    }
    return core::Status::ok();
}

}  // namespace mosaic::android
