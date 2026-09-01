/*
 * Mosaic — bounded Android native runtime-address access.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Resolves runtime addresses only inside materialized Android ELF images.
 * Changelog:
 * - 2026-09-01: initial shared JNI/constructor address-space helpers.
 */
#include <mosaic/android/AndroidNativeLoader.h>

#include <algorithm>
#include <limits>

namespace mosaic::android {
namespace {

constexpr uint32_t kProgramFlagExecute = 0x1;

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) noexcept {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

template <typename Namespace, typename Byte>
core::Status runtimeMemoryImpl(Namespace& loaded,
                               uint64_t runtimeAddress,
                               size_t size,
                               std::span<Byte>& out) {
    out = {};
    if (size == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Android native runtime-memory request is empty");
    }

    for (auto& library : loaded.libraries) {
        if (library.imageBytes.empty() ||
            addWouldOverflow(library.loadBias, library.layout.imageStart)) {
            continue;
        }
        const uint64_t imageRuntimeStart = library.loadBias + library.layout.imageStart;
        if (runtimeAddress < imageRuntimeStart) continue;
        const uint64_t delta = runtimeAddress - imageRuntimeStart;
        if (delta > library.imageBytes.size() ||
            size > library.imageBytes.size() - static_cast<size_t>(delta)) {
            continue;
        }
        out = std::span<Byte>(library.imageBytes.data() + static_cast<size_t>(delta), size);
        return core::Status::ok();
    }

    return core::Status::error(core::StatusCode::NotFound,
                               "Android native runtime address is outside materialized namespace");
}

}  // namespace

core::Status androidNativeRuntimeMemory(
    AndroidNativeLoadedNamespace& loaded,
    uint64_t runtimeAddress,
    size_t size,
    std::span<uint8_t>& out) {
    return runtimeMemoryImpl<AndroidNativeLoadedNamespace, uint8_t>(
        loaded, runtimeAddress, size, out);
}

core::Status androidNativeRuntimeMemory(
    const AndroidNativeLoadedNamespace& loaded,
    uint64_t runtimeAddress,
    size_t size,
    std::span<const uint8_t>& out) {
    return runtimeMemoryImpl<const AndroidNativeLoadedNamespace, const uint8_t>(
        loaded, runtimeAddress, size, out);
}

core::Status readAndroidNativeCString(
    const AndroidNativeLoadedNamespace& loaded,
    uint64_t runtimeAddress,
    size_t maximumBytes,
    std::string& out) {
    out.clear();
    if (maximumBytes == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Android native C string read has zero bound");
    }

    // Resolve one byte at a time so a malformed string cannot cross the end of
    // one image into unrelated host memory. JNI strings are short control data;
    // callers impose small bounds (method/class/signature limits).
    out.reserve(std::min<size_t>(maximumBytes, 256));
    for (size_t index = 0; index < maximumBytes; ++index) {
        if (runtimeAddress > std::numeric_limits<uint64_t>::max() - index) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android native C string address overflows");
        }
        std::span<const uint8_t> byte;
        auto status = androidNativeRuntimeMemory(loaded, runtimeAddress + index, 1, byte);
        if (!status) return status;
        if (byte[0] == 0) return core::Status::ok();
        out.push_back(static_cast<char>(byte[0]));
    }
    out.clear();
    return core::Status::error(core::StatusCode::ResourceExhausted,
                               "Android native C string exceeds configured bound");
}

bool androidNativeRuntimeAddressExecutable(
    const AndroidNativeLoadedNamespace& loaded,
    uint64_t runtimeAddress) noexcept {
    for (const auto& library : loaded.libraries) {
        if (library.planLibraryIndex >= loaded.plan.libraries.size() ||
            runtimeAddress < library.loadBias) {
            continue;
        }
        const uint64_t virtualAddress = runtimeAddress - library.loadBias;
        for (const auto& segment : loaded.plan.libraries[library.planLibraryIndex].elf.loadSegments) {
            if ((segment.flags & kProgramFlagExecute) == 0 || segment.memorySize == 0 ||
                virtualAddress < segment.virtualAddress) {
                continue;
            }
            const uint64_t delta = virtualAddress - segment.virtualAddress;
            if (delta < segment.memorySize) return true;
        }
    }
    return false;
}

}  // namespace mosaic::android
