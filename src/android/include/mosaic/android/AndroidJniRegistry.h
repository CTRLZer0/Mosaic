/*
 * Mosaic — Android JNI native-method registry.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Validates JNI RegisterNatives bindings against loaded DEX metadata and
 *         the executable ranges of the loaded Android ELF namespace.
 * AOSP reference: libnativehelper include_jni/jni.h (JNI 1.6 ABI contract).
 * Changelog:
 * - 2026-09-01: retain native namespace ownership for registered method lifetime.
 * - 2026-09-01: initial bounded native registration registry.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

#include <mosaic/android/AndroidExecution.h>
#include <mosaic/android/AndroidNativeLoader.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidJniNativeMethodRegistration {
    std::string name;
    std::string signature;
    uint64_t functionAddress = 0;
};

struct AndroidJniRegisteredMethod {
    std::string classDescriptor;
    std::string name;
    std::string signature;
    uint64_t functionAddress = 0;
    bool isStatic = false;
};

class AndroidJniRegistry {
public:
    AndroidJniRegistry(const AndroidJniRegistry&) = delete;
    AndroidJniRegistry& operator=(const AndroidJniRegistry&) = delete;

    static core::Status create(
        std::shared_ptr<AndroidExecutionContext> execution,
        std::shared_ptr<AndroidNativeLoadedNamespace> nativeNamespace,
        std::shared_ptr<AndroidJniRegistry>& out);

    core::Status registerNatives(
        std::string_view classDescriptor,
        std::span<const AndroidJniNativeMethodRegistration> methods);

    core::Status unregisterNatives(std::string_view classDescriptor);

    core::Status lookup(std::string_view classDescriptor,
                        std::string_view name,
                        std::string_view signature,
                        AndroidJniRegisteredMethod& out) const;

    [[nodiscard]] size_t registeredMethodCount() const noexcept;
    [[nodiscard]] std::shared_ptr<AndroidNativeLoadedNamespace> nativeNamespace() const noexcept {
        return nativeNamespace_;
    }

private:
    AndroidJniRegistry(std::weak_ptr<AndroidExecutionContext> execution,
                       std::shared_ptr<AndroidNativeLoadedNamespace> nativeNamespace)
        : execution_(std::move(execution)), nativeNamespace_(std::move(nativeNamespace)) {}

    static std::string key(std::string_view classDescriptor,
                           std::string_view name,
                           std::string_view signature);

    std::weak_ptr<AndroidExecutionContext> execution_;
    std::shared_ptr<AndroidNativeLoadedNamespace> nativeNamespace_;
    mutable std::mutex mutex_;
    std::unordered_map<std::string, AndroidJniRegisteredMethod> methods_;
};

}  // namespace mosaic::android
