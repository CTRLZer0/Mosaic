/*
 * Mosaic — experimental Android JNI native bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Locates and invokes a library-local JNI_OnLoad through Mosaic's
 *         native call gate without assuming guest ELF pages are directly callable.
 * Changelog:
 * - 2026-09-01: add 64-bit integer/reference return call gate for JNI dispatch.
 * - 2026-09-01: extend the native call gate for ELF constructors.
 * - 2026-09-01: initial JNI_OnLoad bootstrap contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include <mosaic/android/AndroidNativeSymbols.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

inline constexpr int32_t kAndroidJniVersion11 = 0x00010001;
inline constexpr int32_t kAndroidJniVersion12 = 0x00010002;
inline constexpr int32_t kAndroidJniVersion14 = 0x00010004;
inline constexpr int32_t kAndroidJniVersion16 = 0x00010006;

/// Architecture/execution boundary for guest-native calls. A direct native,
/// AOT or DBT backend can implement this interface without changing JNI/linker
/// semantics. Arguments are raw AArch64-sized words in ABI order.
class AndroidNativeCallGate {
public:
    virtual ~AndroidNativeCallGate() = default;

    virtual core::Status callInt32(uint64_t functionAddress,
                                   std::span<const uint64_t> arguments,
                                   int32_t& result) = 0;

    /// Used by jlong and opaque JNI reference returns. Existing call gates remain
    /// source-compatible and fail closed until their execution backend supports
    /// the complete AArch64 x0 return value.
    virtual core::Status callUInt64(uint64_t,
                                    std::span<const uint64_t>,
                                    uint64_t&) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android native call gate does not support 64-bit guest returns");
    }

    /// ELF DT_INIT/DT_INIT_ARRAY entries are void(void). Existing JNI-only gates
    /// remain source-compatible and fail closed until they opt into constructor
    /// execution explicitly.
    virtual core::Status callVoid(uint64_t,
                                  std::span<const uint64_t>) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android native call gate does not support void guest calls");
    }
};

struct AndroidJniOnLoadResult {
    bool present = false;
    bool invoked = false;
    uint64_t functionAddress = 0;
    int32_t jniVersion = 0;
};

bool isSupportedAndroidJniVersion(int32_t version) noexcept;

/// Looks up JNI_OnLoad only in `libraryIndex` (never in dependencies), verifies
/// that it denotes an executable function, then invokes it as
/// `jint JNI_OnLoad(JavaVM*, void*)` through the supplied call gate. JNI_OnLoad
/// is optional; absence succeeds with `present == false`.
core::Status invokeAndroidJniOnLoad(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibraryImageView> images,
    size_t libraryIndex,
    uint64_t javaVmAddress,
    AndroidNativeCallGate& callGate,
    AndroidJniOnLoadResult& out);

}  // namespace mosaic::android
