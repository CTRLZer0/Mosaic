/*
 * Mosaic — Android platform-backend ownership registry implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/android/AndroidBackendOwnership.h>

#include <mosaic/android/AndroidPlatformBackend.h>

#include <mutex>
#include <unordered_map>

namespace mosaic::android {
namespace {

std::mutex& registryMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

std::unordered_map<AndroidPlatformBackend*, std::weak_ptr<AndroidPlatformBackend>>& registry() {
    static auto* values =
        new std::unordered_map<AndroidPlatformBackend*, std::weak_ptr<AndroidPlatformBackend>>;
    return *values;
}

void pruneExpiredLocked() {
    for (auto iterator = registry().begin(); iterator != registry().end();) {
        if (iterator->second.expired()) iterator = registry().erase(iterator);
        else ++iterator;
    }
}

}  // namespace

void registerAndroidBackendOwner(
    const std::shared_ptr<AndroidPlatformBackend>& backend) noexcept {
    if (!backend) return;
    std::lock_guard lock(registryMutex());
    pruneExpiredLocked();
    registry()[backend.get()] = backend;
}

void unregisterAndroidBackendOwner(AndroidPlatformBackend* backend) noexcept {
    if (backend == nullptr) return;
    std::lock_guard lock(registryMutex());
    registry().erase(backend);
}

std::shared_ptr<AndroidPlatformBackend> retainAndroidBackendOwner(
    AndroidPlatformBackend* backend) noexcept {
    if (backend == nullptr) return {};
    std::lock_guard lock(registryMutex());
    const auto iterator = registry().find(backend);
    if (iterator == registry().end()) return {};
    auto retained = iterator->second.lock();
    if (!retained) registry().erase(iterator);
    return retained;
}

}  // namespace mosaic::android
