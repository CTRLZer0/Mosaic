/*
 * Mosaic — experimental Android JNI native bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Validates and invokes library-local JNI_OnLoad through Mosaic's
 *         architecture-neutral native call gate.
 * Changelog:
 * - 2026-09-01: initial JNI_OnLoad bootstrap implementation.
 */
#include <mosaic/android/AndroidJniBootstrap.h>

#include <array>
#include <limits>

namespace mosaic::android {
namespace {

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

const AndroidNativeLibraryImageView* findImage(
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

bool executableVirtualAddress(const AndroidElfInfo& elf, uint64_t address) {
    constexpr uint32_t kProgramFlagExecute = 0x1;
    for (const auto& segment : elf.loadSegments) {
        if ((segment.flags & kProgramFlagExecute) == 0 || address < segment.virtualAddress) continue;
        const uint64_t delta = address - segment.virtualAddress;
        if (delta < segment.memorySize) return true;
    }
    return false;
}

}  // namespace

bool isSupportedAndroidJniVersion(int32_t version) noexcept {
    return version == kAndroidJniVersion11 ||
           version == kAndroidJniVersion12 ||
           version == kAndroidJniVersion14 ||
           version == kAndroidJniVersion16;
}

core::Status invokeAndroidJniOnLoad(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibraryImageView> images,
    size_t libraryIndex,
    uint64_t javaVmAddress,
    AndroidNativeCallGate& callGate,
    AndroidJniOnLoadResult& out) {
    out = {};
    if (libraryIndex >= plan.libraries.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "JNI_OnLoad library index is outside native link plan");
    }
    if (javaVmAddress == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "JNI_OnLoad requires a non-null JavaVM address");
    }

    const auto* image = findImage(images, libraryIndex);
    if (image == nullptr) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI_OnLoad library image is missing or duplicated");
    }

    AndroidElfDynamicSymbol symbol;
    auto status = lookupAndroidElfExport(image->bytes,
                                         plan.libraries[libraryIndex].elf,
                                         "JNI_OnLoad",
                                         symbol);
    if (!status) {
        if (status.code == core::StatusCode::NotFound) return core::Status::ok();
        return status;
    }

    constexpr uint8_t kElfSymbolTypeFunction = 2;
    if (symbol.type != kElfSymbolTypeFunction ||
        !executableVirtualAddress(plan.libraries[libraryIndex].elf, symbol.value)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "JNI_OnLoad does not reference an executable ELF function");
    }
    if (addWouldOverflow(image->loadBias, symbol.value)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "JNI_OnLoad address overflows native load bias");
    }

    out.present = true;
    out.functionAddress = image->loadBias + symbol.value;
    const std::array<uint64_t, 2> arguments = {javaVmAddress, 0};
    int32_t returnedVersion = 0;
    status = callGate.callInt32(out.functionAddress, arguments, returnedVersion);
    if (!status) return status;

    out.invoked = true;
    out.jniVersion = returnedVersion;
    if (!isSupportedAndroidJniVersion(returnedVersion)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "JNI_OnLoad returned an unsupported Android JNI version");
    }
    return core::Status::ok();
}

}  // namespace mosaic::android
