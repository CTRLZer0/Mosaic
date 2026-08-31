/*
 * Mosaic — Android ANativeWindow semantic ABI implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: retained opaque handles over AndroidNativeWindow. No window, buffer
 *         queue, graphics provider or presentation transport is reimplemented.
 */
#include <mosaic/android/AndroidNativeWindowABI.h>

#include <atomic>
#include <limits>
#include <memory>
#include <mutex>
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

bool registered(const AndroidNativeWindowRef* ref) noexcept {
    if (ref == nullptr) return false;
    std::lock_guard lock(registryMutex());
    return registry().contains(ref);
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

AndroidNativeWindowRef* androidNativeWindowFromSurface(
    AndroidExecutionContext& execution,
    AndroidObjectHandle surface) noexcept {
    auto retained = execution.retainNativeWindowForSurface(surface);
    if (!retained) return nullptr;
    auto* ref = new (std::nothrow) AndroidNativeWindowRef;
    if (ref == nullptr) return nullptr;
    ref->window = std::move(retained);
    {
        std::lock_guard lock(registryMutex());
        registry().insert(ref);
    }
    return ref;
}

bool androidNativeWindowAcquire(AndroidNativeWindowRef* window) noexcept {
    if (!registered(window)) return false;
    uint32_t current = window->references.load(std::memory_order_relaxed);
    while (current != 0 && current != std::numeric_limits<uint32_t>::max()) {
        if (window->references.compare_exchange_weak(
                current, current + 1u,
                std::memory_order_acq_rel,
                std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

void androidNativeWindowRelease(AndroidNativeWindowRef* window) noexcept {
    if (!registered(window)) return;
    const uint32_t previous = window->references.fetch_sub(1u, std::memory_order_acq_rel);
    if (previous != 1u) return;
    {
        std::lock_guard lock(registryMutex());
        registry().erase(window);
    }
    delete window;
}

bool androidNativeWindowIsValid(const AndroidNativeWindowRef* window) noexcept {
    return registered(window) && window->references.load(std::memory_order_acquire) != 0 &&
           window->window != nullptr;
}

AndroidNativeWindow* androidNativeWindowResolve(AndroidNativeWindowRef* window) noexcept {
    return androidNativeWindowIsValid(window) ? window->window.get() : nullptr;
}

int32_t androidNativeWindowWidth(const AndroidNativeWindowRef* window) noexcept {
    if (!androidNativeWindowIsValid(window)) return 0;
    const uint32_t value = window->window->width();
    return value <= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
        ? static_cast<int32_t>(value) : 0;
}

int32_t androidNativeWindowHeight(const AndroidNativeWindowRef* window) noexcept {
    if (!androidNativeWindowIsValid(window)) return 0;
    const uint32_t value = window->window->height();
    return value <= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
        ? static_cast<int32_t>(value) : 0;
}

int32_t androidNativeWindowFormat(const AndroidNativeWindowRef* window) noexcept {
    return androidNativeWindowIsValid(window)
        ? static_cast<int32_t>(window->window->format()) : 0;
}

core::Status androidNativeWindowSetBuffersGeometry(AndroidNativeWindowRef* window,
                                                   int32_t width,
                                                   int32_t height,
                                                   int32_t format) {
    auto* resolved = androidNativeWindowResolve(window);
    bool formatValid = false;
    const auto decoded = decodeFormat(format, formatValid);
    if (resolved == nullptr || width <= 0 || height <= 0 || !formatValid) {
        return invalid("ANativeWindow setBuffersGeometry arguments are invalid");
    }
    return resolved->setBuffersGeometry(static_cast<uint32_t>(width),
                                        static_cast<uint32_t>(height), decoded);
}

core::Status androidNativeWindowLock(AndroidNativeWindowRef* window,
                                     AndroidNativeWindowABIBuffer& out) {
    out = {};
    auto* resolved = androidNativeWindowResolve(window);
    if (resolved == nullptr) return invalid("ANativeWindow lock handle is invalid");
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
    auto* resolved = androidNativeWindowResolve(window);
    return resolved != nullptr ? resolved->unlockAndPost()
                               : invalid("ANativeWindow unlock/post handle is invalid");
}

core::Status androidNativeWindowCancel(AndroidNativeWindowRef* window) {
    auto* resolved = androidNativeWindowResolve(window);
    return resolved != nullptr ? resolved->cancelLockedBuffer()
                               : invalid("ANativeWindow cancel handle is invalid");
}

}  // namespace mosaic::android
