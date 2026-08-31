/*
 * Mosaic — Android ANativeWindow semantic ABI implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: retained opaque handles over AndroidNativeWindow. No window, buffer
 *         queue, graphics provider or presentation transport is reimplemented.
 * Changelog:
 * - 2026-09-01: centralize retained-handle construction for Surface/JNI/WSI users.
 */
#include <mosaic/android/AndroidNativeWindowABI.h>

#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <unordered_set>

namespace mosaic::android {
namespace {

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

std::mutex& registryMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

std::unordered_set<const AndroidNativeWindowRef*>& registry() {
    static auto* handles = new std::unordered_set<const AndroidNativeWindowRef*>;
    return *handles;
}

AndroidNativeWindowFormat decodeFormat(int32_t format, bool& valid) noexcept {
    valid = format == static_cast<int32_t>(AndroidNativeWindowFormat::RGBA8888) ||
            format == static_cast<int32_t>(AndroidNativeWindowFormat::RGBX8888);
    return static_cast<AndroidNativeWindowFormat>(format);
}

}  // namespace

struct AndroidNativeWindowRef {
    std::atomic<uint32_t> references{1};
    std::shared_ptr<AndroidNativeWindow> window;
};

AndroidNativeWindowRef* androidNativeWindowRetain(
    std::shared_ptr<AndroidNativeWindow> window) noexcept {
    if (!window) return nullptr;
    auto* ref = new (std::nothrow) AndroidNativeWindowRef;
    if (ref == nullptr) return nullptr;
    ref->window = std::move(window);
    {
        std::lock_guard lock(registryMutex());
        registry().insert(ref);
    }
    return ref;
}

AndroidNativeWindowRef* androidNativeWindowFromSurface(
    AndroidExecutionContext& execution,
    AndroidObjectHandle surface) noexcept {
    return androidNativeWindowRetain(execution.retainNativeWindowForSurface(surface));
}

bool androidNativeWindowAcquire(AndroidNativeWindowRef* window) noexcept {
    if (window == nullptr) return false;
    std::lock_guard lock(registryMutex());
    if (!registry().contains(window)) return false;
    const uint32_t current = window->references.load(std::memory_order_relaxed);
    if (current == 0 || current == std::numeric_limits<uint32_t>::max()) return false;
    window->references.store(current + 1u, std::memory_order_release);
    return true;
}

void androidNativeWindowRelease(AndroidNativeWindowRef* window) noexcept {
    if (window == nullptr) return;
    bool destroy = false;
    {
        std::lock_guard lock(registryMutex());
        if (!registry().contains(window)) return;
        const uint32_t current = window->references.load(std::memory_order_relaxed);
        if (current == 0) return;
        if (current == 1u) {
            window->references.store(0, std::memory_order_release);
            registry().erase(window);
            destroy = true;
        } else {
            window->references.store(current - 1u, std::memory_order_release);
        }
    }
    if (destroy) delete window;
}

std::shared_ptr<AndroidNativeWindow> androidNativeWindowRetainResolved(
    const AndroidNativeWindowRef* window) noexcept {
    if (window == nullptr) return {};
    std::lock_guard lock(registryMutex());
    if (!registry().contains(window) ||
        window->references.load(std::memory_order_acquire) == 0) {
        return {};
    }
    return window->window;
}

bool androidNativeWindowIsValid(const AndroidNativeWindowRef* window) noexcept {
    return static_cast<bool>(androidNativeWindowRetainResolved(window));
}

int32_t androidNativeWindowWidth(const AndroidNativeWindowRef* window) noexcept {
    auto resolved = androidNativeWindowRetainResolved(window);
    if (!resolved) return 0;
    const uint32_t value = resolved->width();
    return value <= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
        ? static_cast<int32_t>(value) : 0;
}

int32_t androidNativeWindowHeight(const AndroidNativeWindowRef* window) noexcept {
    auto resolved = androidNativeWindowRetainResolved(window);
    if (!resolved) return 0;
    const uint32_t value = resolved->height();
    return value <= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
        ? static_cast<int32_t>(value) : 0;
}

int32_t androidNativeWindowFormat(const AndroidNativeWindowRef* window) noexcept {
    auto resolved = androidNativeWindowRetainResolved(window);
    return resolved ? static_cast<int32_t>(resolved->format()) : 0;
}

core::Status androidNativeWindowSetBuffersGeometry(AndroidNativeWindowRef* window,
                                                   int32_t width,
                                                   int32_t height,
                                                   int32_t format) {
    auto resolved = androidNativeWindowRetainResolved(window);
    bool formatValid = false;
    const auto decoded = decodeFormat(format, formatValid);
    if (!resolved || width <= 0 || height <= 0 || !formatValid) {
        return invalid("ANativeWindow setBuffersGeometry arguments are invalid");
    }
    return resolved->setBuffersGeometry(static_cast<uint32_t>(width),
                                        static_cast<uint32_t>(height), decoded);
}

core::Status androidNativeWindowLock(AndroidNativeWindowRef* window,
                                     AndroidNativeWindowABIBuffer& out) {
    out = {};
    auto resolved = androidNativeWindowRetainResolved(window);
    if (!resolved) return invalid("ANativeWindow lock handle is invalid");
    AndroidNativeWindowBuffer buffer;
    auto status = resolved->lock(buffer);
    if (!status) return status;
    out.width = static_cast<int32_t>(buffer.width);
    out.height = static_cast<int32_t>(buffer.height);
    out.stride = static_cast<int32_t>(buffer.stride);
    out.format = static_cast<int32_t>(buffer.format);
    out.bits = buffer.bits;
    return core::Status::ok();
}

core::Status androidNativeWindowUnlockAndPost(AndroidNativeWindowRef* window) {
    auto resolved = androidNativeWindowRetainResolved(window);
    return resolved ? resolved->unlockAndPost()
                    : invalid("ANativeWindow unlock/post handle is invalid");
}

core::Status androidNativeWindowCancel(AndroidNativeWindowRef* window) {
    auto resolved = androidNativeWindowRetainResolved(window);
    return resolved ? resolved->cancelLockedBuffer()
                    : invalid("ANativeWindow cancel handle is invalid");
}

}  // namespace mosaic::android
