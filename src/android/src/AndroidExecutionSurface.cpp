/*
 * Mosaic — Android execution surface bindings.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: binds interpreted framework Surface objects to Mosaic WindowServer
 *         identities and AndroidNativeWindow. No BufferQueue/SurfaceFlinger or
 *         second compositor state is owned here.
 * AOSP references:
 * - frameworks/base/core/java/android/view/SurfaceView.java
 * - frameworks/base/core/java/android/view/Surface.java
 * - frameworks/native/libs/nativewindow/ANativeWindow.cpp
 * Changelog:
 * - 2026-08-31: expose shared ownership for ANativeWindow acquire/release semantics.
 * - 2026-08-31: add reusable SurfaceView/Holder/Surface materialization.
 * - 2026-08-31: initial Activity -> SurfaceView -> Surface -> ANativeWindow binding.
 */
#include <mosaic/android/AndroidExecution.h>

#include <mosaic/core/GuestWindowProtocol.h>

#include <memory>
#include <utility>

namespace mosaic::android {
namespace {

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

}  // namespace

core::Status AndroidExecutionContext::bindActivityWindow(
    AndroidObjectHandle activity,
    AndroidActivityWindowBinding binding) {
    auto* activityObject = mutableObject(activity);
    if (activityObject == nullptr) {
        return invalid("Android Activity window binding requires a valid object");
    }
    if (activityObject->kind != AndroidObjectKind::Activity &&
        activityObject->kind != AndroidObjectKind::Generic) {
        return invalid("Android Activity window binding received an incompatible object");
    }
    if (backend_ == nullptr || binding.windowID == 0 || binding.width == 0 ||
        binding.height == 0 || binding.screenWidth == 0 || binding.screenHeight == 0 ||
        !core::isGuestWindowProtocolToken(binding.inputKey)) {
        return invalid("Android Activity window binding is incomplete");
    }

    bool found = false;
    const auto snapshot = backend_->windowSnapshot();
    for (const auto& window : snapshot.windows) {
        if (window.id == binding.windowID) {
            found = true;
            break;
        }
    }
    if (!found) {
        return invalid("Android Activity binding references a window absent from Mosaic WindowServer");
    }

    activityObject->kind = AndroidObjectKind::Activity;
    activityWindows_[activity] = std::move(binding);
    return core::Status::ok();
}

core::Status AndroidExecutionContext::ensureSurfaceForView(
    AndroidObjectHandle surfaceView,
    AndroidObjectHandle& surfaceOut) {
    surfaceOut = 0;
    auto* view = mutableObject(surfaceView);
    if (view == nullptr || view->kind != AndroidObjectKind::SurfaceView) {
        return invalid("Android Surface requires a SurfaceView owner");
    }
    if (view->contextHandle == 0) {
        return invalid("Android SurfaceView has no Context binding");
    }

    if (view->relatedHandle != 0) {
        auto* holder = mutableObject(view->relatedHandle);
        if (holder != nullptr && holder->kind == AndroidObjectKind::SurfaceHolder &&
            holder->relatedHandle != 0) {
            const auto* surface = object(holder->relatedHandle);
            if (surface != nullptr && surface->kind == AndroidObjectKind::Surface &&
                surfaceWindows_.contains(surface->handle)) {
                surfaceOut = surface->handle;
                return core::Status::ok();
            }
        }
    }

    const auto binding = activityWindows_.find(view->contextHandle);
    if (binding == activityWindows_.end()) {
        return invalid("Android SurfaceView Context is not bound to a Mosaic Activity window");
    }

    AndroidObjectHandle holderHandle = view->relatedHandle;
    AndroidObjectInfo* holder = nullptr;
    if (holderHandle == 0) {
        auto status = allocateObject("Landroid/view/SurfaceHolder;", holderHandle);
        if (!status) return status;
        holder = mutableObject(holderHandle);
        if (holder == nullptr) return invalid("Android SurfaceHolder allocation lost its handle");
        holder->kind = AndroidObjectKind::SurfaceHolder;
        holder->contextHandle = view->contextHandle;
        view = mutableObject(surfaceView);
        if (view == nullptr) return invalid("Android SurfaceView handle became invalid");
        view->relatedHandle = holderHandle;
    } else {
        holder = mutableObject(holderHandle);
        if (holder == nullptr || holder->kind != AndroidObjectKind::SurfaceHolder) {
            return invalid("Android SurfaceView holder relation is corrupt");
        }
    }

    AndroidObjectHandle surfaceHandle = 0;
    auto status = allocateObject("Landroid/view/Surface;", surfaceHandle);
    if (!status) return status;
    auto* surface = mutableObject(surfaceHandle);
    if (surface == nullptr) return invalid("Android Surface allocation lost its handle");
    surface->kind = AndroidObjectKind::Surface;
    surface->contextHandle = view->contextHandle;
    surface->relatedHandle = surfaceView;

    AndroidNativeWindowConfig nativeConfig;
    nativeConfig.windowID = binding->second.windowID;
    nativeConfig.width = binding->second.width;
    nativeConfig.height = binding->second.height;
    nativeConfig.screenWidth = binding->second.screenWidth;
    nativeConfig.screenHeight = binding->second.screenHeight;
    nativeConfig.format = AndroidNativeWindowFormat::RGBA8888;
    nativeConfig.inputKey = binding->second.inputKey;

    auto nativeWindow = std::make_shared<AndroidNativeWindow>();
    status = AndroidNativeWindow::create(*backend_, std::move(nativeConfig), *nativeWindow);
    if (!status) return status;

    surfaceWindows_[surfaceHandle] = std::move(nativeWindow);
    holder = mutableObject(holderHandle);
    if (holder == nullptr) return invalid("Android SurfaceHolder handle became invalid");
    holder->relatedHandle = surfaceHandle;
    surfaceOut = surfaceHandle;
    return core::Status::ok();
}

core::Status AndroidExecutionContext::materializeSurfaceView(
    AndroidObjectHandle context,
    AndroidObjectHandle& surfaceView,
    AndroidObjectHandle& holder,
    AndroidObjectHandle& surface) {
    surfaceView = 0;
    holder = 0;
    surface = 0;
    const auto* contextObject = object(context);
    if (contextObject == nullptr || contextObject->kind != AndroidObjectKind::Activity ||
        !activityWindows_.contains(context)) {
        return invalid("Android SurfaceView requires a WindowServer-bound Activity Context");
    }

    auto status = allocateObject("Landroid/view/SurfaceView;", surfaceView);
    if (!status) return status;
    auto* view = mutableObject(surfaceView);
    if (view == nullptr) return invalid("Android SurfaceView allocation lost its handle");
    view->kind = AndroidObjectKind::SurfaceView;
    view->contextHandle = context;

    status = ensureSurfaceForView(surfaceView, surface);
    if (!status) return status;
    view = mutableObject(surfaceView);
    if (view == nullptr || view->relatedHandle == 0) {
        return invalid("Android SurfaceView did not retain its SurfaceHolder");
    }
    holder = view->relatedHandle;
    return core::Status::ok();
}

AndroidNativeWindow* AndroidExecutionContext::nativeWindowForSurface(
    AndroidObjectHandle surface) noexcept {
    const auto iterator = surfaceWindows_.find(surface);
    return iterator == surfaceWindows_.end() ? nullptr : iterator->second.get();
}

const AndroidNativeWindow* AndroidExecutionContext::nativeWindowForSurface(
    AndroidObjectHandle surface) const noexcept {
    const auto iterator = surfaceWindows_.find(surface);
    return iterator == surfaceWindows_.end() ? nullptr : iterator->second.get();
}

std::shared_ptr<AndroidNativeWindow> AndroidExecutionContext::retainNativeWindowForSurface(
    AndroidObjectHandle surface) const noexcept {
    const auto iterator = surfaceWindows_.find(surface);
    return iterator == surfaceWindows_.end() ? std::shared_ptr<AndroidNativeWindow>{}
                                             : iterator->second;
}

}  // namespace mosaic::android
