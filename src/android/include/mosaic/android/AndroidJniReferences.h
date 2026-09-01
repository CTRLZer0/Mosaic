/*
 * Mosaic — Android JNI reference capability table.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Owns bounded local/global JNI reference capabilities independently
 *         from the DEX interpreter and native-call backend. Multiple JNI refs
 *         may point at the same Java identity while retaining distinct lifetime.
 * AOSP reference: platform/libnativehelper/include_jni/jni.h.
 * Changelog:
 * - 2026-09-01: enforce thread ownership when resolving local references.
 * - 2026-09-01: initial local/global class and object reference table.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#include <mosaic/android/AndroidExecution.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

enum class AndroidJniReferenceStrength : uint8_t {
    Local,
    Global,
};

enum class AndroidJniReferenceTargetKind : uint8_t {
    Object,
    Class,
};

struct AndroidJniReferenceTarget {
    AndroidJniReferenceTargetKind kind = AndroidJniReferenceTargetKind::Object;
    AndroidObjectHandle object = 0;
    std::string classDescriptor;
};

/// Opaque JNI handles are host capabilities, not guest-memory addresses. The
/// table validates every capability before exposing the underlying Mosaic Java
/// identity and scopes local references to the creating native thread.
class AndroidJniReferenceTable {
public:
    AndroidJniReferenceTable(const AndroidJniReferenceTable&) = delete;
    AndroidJniReferenceTable& operator=(const AndroidJniReferenceTable&) = delete;

    static core::Status create(std::shared_ptr<AndroidExecutionContext> execution,
                               std::shared_ptr<AndroidJniReferenceTable>& out);

    core::Status makeObject(AndroidObjectHandle object,
                            AndroidJniReferenceStrength strength,
                            uint64_t& outReference);
    core::Status makeClass(std::string_view classDescriptor,
                           AndroidJniReferenceStrength strength,
                           uint64_t& outReference);

    core::Status duplicate(uint64_t sourceReference,
                           AndroidJniReferenceStrength strength,
                           uint64_t& outReference);

    core::Status release(uint64_t reference,
                         AndroidJniReferenceStrength expectedStrength);

    core::Status resolveObject(uint64_t reference,
                               AndroidObjectHandle& outObject) const;
    core::Status resolveClass(uint64_t reference,
                              std::string& outDescriptor) const;
    core::Status target(uint64_t reference,
                        AndroidJniReferenceTarget& out) const;

    core::Status sameObject(uint64_t lhs,
                            uint64_t rhs,
                            bool& outSame) const;

    /// Releases every local capability owned by `thread`. Global references are
    /// deliberately untouched and survive thread detach until DeleteGlobalRef.
    void releaseLocalsForThread(std::thread::id thread) noexcept;

    [[nodiscard]] size_t referenceCount() const noexcept;
    [[nodiscard]] size_t globalReferenceCount() const noexcept;

private:
    struct Impl;
    explicit AndroidJniReferenceTable(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

}  // namespace mosaic::android
