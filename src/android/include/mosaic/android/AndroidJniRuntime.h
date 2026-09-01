/*
 * Mosaic — minimal Android JNI 1.6 runtime bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Provides ABI-shaped JavaVM/JNIEnv callback tables, native method
 *         registration and one authoritative JNI reference-capability store.
 * AOSP reference: platform/libnativehelper/include_jni/jni.h.
 * Changelog:
 * - 2026-09-01: centralize local/global class/object reference capabilities.
 * - 2026-09-01: initial GetEnv/FindClass/RegisterNatives bridge.
 */
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include <mosaic/android/AndroidExecution.h>
#include <mosaic/android/AndroidJniBootstrap.h>
#include <mosaic/android/AndroidJniReferences.h>
#include <mosaic/android/AndroidJniRegistry.h>
#include <mosaic/android/AndroidNativeMemoryAccess.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

inline constexpr int32_t kAndroidJniOk = 0;
inline constexpr int32_t kAndroidJniErr = -1;
inline constexpr int32_t kAndroidJniDetached = -2;
inline constexpr int32_t kAndroidJniEVersion = -3;

class AndroidJniRuntime : public std::enable_shared_from_this<AndroidJniRuntime> {
public:
    AndroidJniRuntime(const AndroidJniRuntime&) = delete;
    AndroidJniRuntime& operator=(const AndroidJniRuntime&) = delete;
    ~AndroidJniRuntime();

    static core::Status create(
        std::shared_ptr<AndroidExecutionContext> execution,
        std::shared_ptr<AndroidNativeLoadedNamespace> nativeNamespace,
        std::shared_ptr<AndroidNativeMemoryAccess> memoryAccess,
        std::shared_ptr<AndroidJniRuntime>& out);

    /// Guest-visible address of an ABI-shaped JavaVM object. The first word is
    /// a pointer to the JNIInvokeInterface-compatible callback table.
    [[nodiscard]] uint64_t javaVmAddress() const noexcept;

    core::Status attachCurrentThread(uint64_t& envAddress);
    core::Status detachCurrentThread();

    /// Attaches the caller and invokes the library-local JNI_OnLoad through the
    /// normal native call gate using this runtime's JavaVM capability.
    core::Status invokeOnLoad(size_t libraryIndex,
                              AndroidNativeCallGate& callGate,
                              AndroidJniOnLoadResult& out);

    [[nodiscard]] std::shared_ptr<AndroidJniRegistry> registry() const noexcept;
    [[nodiscard]] std::shared_ptr<AndroidJniReferenceTable> references() const noexcept;

    /// Test/bridge helpers used by ABI callbacks and AndroidJniMethodInvoker.
    core::Status findClass(std::string_view jniName, uint64_t& classHandle);
    core::Status makeLocalObjectReference(AndroidObjectHandle object,
                                          uint64_t& reference);
    core::Status resolveObjectReference(uint64_t reference,
                                        AndroidObjectHandle& object) const;
    core::Status registerNativesFromGuest(uint64_t classHandle,
                                          uint64_t methodsAddress,
                                          int32_t methodCount);
    core::Status unregisterNatives(uint64_t classHandle);

private:
    struct Impl;
    explicit AndroidJniRuntime(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace mosaic::android
