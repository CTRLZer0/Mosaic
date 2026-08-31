/*
 * Mosaic — Android graphics surface adapter implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Metal-first Android surface routing over Mosaic WindowServer,
 *         independent ANGLE drawables, secure shared IOSurface transport and
 *         SurfaceSlot recovery. EGL context/share-group ownership stays outside
 *         drawable-only surfaces.
 * Changelog:
 * - 2026-08-31: split GLES drawable ownership from optional default contexts.
 * - 2026-08-31: render/present GLES directly through a shared IOSurface when available.
 * - 2026-08-31: retain optional platform-backend ownership for native surface lifetimes.
 * - 2026-08-31: add real ANGLE/Metal GLES context and SurfaceSlot presentation.
 */
#include <mosaic/android/AndroidGraphicsSurface.h>

#include <mosaic/core/GuestWindowProtocol.h>
#include <mosaic/graphics/GraphicsBackendC.h>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <string>
#include <utility>

namespace mosaic::android {
namespace {

constexpr uint32_t kMaximumExtent = 8192u;
constexpr size_t kMaximumReadbackBytes = 128u * 1024u * 1024u;
constexpr uint32_t kGLRGBA = 0x1908u;
constexpr uint32_t kGLUnsignedByte = 0x1401u;
constexpr uint32_t kGLNoError = 0u;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

bool validExtent(uint32_t width, uint32_t height) noexcept {
    return width > 0 && height > 0 && width <= kMaximumExtent && height <= kMaximumExtent;
}

bool windowExists(const AndroidPlatformBackend& backend, AndroidWindowID id) {
    const auto snapshot = backend.windowSnapshot();
    return std::any_of(snapshot.windows.begin(), snapshot.windows.end(),
                       [&](const auto& window) { return window.id == id; });
}

bool expectedAppleBackend(AndroidGraphicsAPI api,
                          const AndroidGraphicsSelection& selection) noexcept {
#if defined(__APPLE__)
    if (!selection.hardwareAccelerated || !selection.metalBacked) return false;
    switch (api) {
        case AndroidGraphicsAPI::PlatformUI:
            return selection.mosaicBackend == MOSAICGraphicsBackendNativeMetal;
        case AndroidGraphicsAPI::OpenGLES:
            return selection.mosaicBackend == MOSAICGraphicsBackendANGLE;
        case AndroidGraphicsAPI::Vulkan:
            return selection.mosaicBackend == MOSAICGraphicsBackendMoltenVK;
        case AndroidGraphicsAPI::Raster:
            return false;
    }
#else
    (void)api;
    (void)selection;
    return true;
#endif
    return false;
}

size_t frameByteCount(uint32_t width, uint32_t height) noexcept {
    if (!validExtent(width, height)) return 0;
    const size_t row = static_cast<size_t>(width) * 4u;
    if (row / 4u != width || height > std::numeric_limits<size_t>::max() / row) return 0;
    const size_t bytes = row * static_cast<size_t>(height);
    return bytes <= kMaximumReadbackBytes ? bytes : 0;
}

}  // namespace

core::Status AndroidGraphicsSurface::create(AndroidPlatformBackend& backend,
                                            AndroidGraphicsSurfaceConfig config,
                                            AndroidGraphicsSurface& out) {
    return createInternal(backend, {}, std::move(config), true, out);
}

core::Status AndroidGraphicsSurface::create(std::shared_ptr<AndroidPlatformBackend> backend,
                                            AndroidGraphicsSurfaceConfig config,
                                            AndroidGraphicsSurface& out) {
    if (!backend) return invalid("Android graphics surface backend owner is null");
    AndroidPlatformBackend& reference = *backend;
    return createInternal(reference, std::move(backend), std::move(config), true, out);
}

core::Status AndroidGraphicsSurface::createDrawable(
    AndroidPlatformBackend& backend,
    AndroidGraphicsSurfaceConfig config,
    AndroidGraphicsSurface& out) {
    return createInternal(backend, {}, std::move(config), false, out);
}

core::Status AndroidGraphicsSurface::createDrawable(
    std::shared_ptr<AndroidPlatformBackend> backend,
    AndroidGraphicsSurfaceConfig config,
    AndroidGraphicsSurface& out) {
    if (!backend) return invalid("Android graphics drawable backend owner is null");
    AndroidPlatformBackend& reference = *backend;
    return createInternal(reference, std::move(backend), std::move(config), false, out);
}

core::Status AndroidGraphicsSurface::createInternal(
    AndroidPlatformBackend& backend,
    std::shared_ptr<AndroidPlatformBackend> owner,
    AndroidGraphicsSurfaceConfig config,
    bool createDefaultContext,
    AndroidGraphicsSurface& out) {
    if (config.api == AndroidGraphicsAPI::Raster) {
        return unsupported("AndroidGraphicsSurface is reserved for GPU-backed UI/GLES/Vulkan workloads");
    }
    if (config.windowID == 0 || !validExtent(config.width, config.height) ||
        config.screenWidth == 0 || config.screenHeight == 0 ||
        config.screenWidth > core::kGuestWindowMaximumExtent ||
        config.screenHeight > core::kGuestWindowMaximumExtent ||
        !core::isGuestWindowProtocolToken(config.inputKey)) {
        return invalid("Android graphics surface configuration is invalid");
    }
    if (!windowExists(backend, config.windowID)) {
        return invalid("Android graphics surface requires a Mosaic WindowServer window");
    }

    AndroidGraphicsSelection selection;
    auto status = backend.selectGraphicsBackend(config.api, false, selection);
    if (!status) return status;
    if (!expectedAppleBackend(config.api, selection)) {
        return unsupported("Android graphics surface did not resolve a Metal-backed Mosaic provider");
    }

    AndroidGraphicsSurface candidate;
    candidate.backendOwner_ = std::move(owner);
    candidate.backend_ = &backend;
    candidate.config_ = std::move(config);
    candidate.selection_ = std::move(selection);

    if (candidate.config_.api == AndroidGraphicsAPI::OpenGLES) {
        if (!MOSAICAngleProviderIsReady()) {
            return unsupported("Mosaic staged ANGLE provider is unavailable for Android GLES");
        }

#if defined(__APPLE__)
        if (MOSAICSharedSurfaceTransportAvailable() &&
            MOSAICAngleProviderSupportsIOSurface()) {
            candidate.sharedSurface_.reset(MOSAICSharedIOSurfaceCreate(
                candidate.config_.width, candidate.config_.height));
            void* iosurface = MOSAICSharedIOSurfaceGetObject(candidate.sharedSurface_.get());
            if (candidate.sharedSurface_ != nullptr && iosurface != nullptr) {
                candidate.angleSurface_.reset(MOSAICAngleSurfaceCreateWithIOSurface(
                    iosurface, candidate.config_.width, candidate.config_.height));
                MOSAICAngleSurfaceInfo info{};
                const bool validSurface = candidate.angleSurface_ != nullptr &&
                    MOSAICAngleSurfaceGetInfo(candidate.angleSurface_.get(), &info) &&
                    info.width == candidate.config_.width &&
                    info.height == candidate.config_.height &&
                    info.external_iosurface;
                if (validSurface && MOSAICSharedSurfaceTransportBind(
                        candidate.config_.windowID, candidate.sharedSurface_.get())) {
                    candidate.zeroCopyBound_ = true;
                } else {
                    candidate.angleSurface_.reset();
                    candidate.sharedSurface_.reset();
                }
            }
        }
#endif

        if (candidate.angleSurface_ == nullptr) {
            candidate.angleSurface_.reset(MOSAICAngleSurfaceCreate(
                candidate.config_.width, candidate.config_.height));
        }
        if (candidate.angleSurface_ == nullptr) {
            return unsupported("Mosaic ANGLE provider could not create the Android GLES drawable");
        }

        if (createDefaultContext) {
            candidate.angleContext_.reset(MOSAICAngleContextCreateDetached(
                MOSAICGraphicsAPIOpenGLES, nullptr, 0));
            if (candidate.angleContext_ == nullptr) {
                return unsupported("Mosaic ANGLE provider could not create the Android GLES context");
            }
            MOSAICAngleContextInfo info{};
            if (!MOSAICAngleContextGetInfo(candidate.angleContext_.get(), &info) ||
                info.guest_api != MOSAICGraphicsAPIOpenGLES) {
                return core::Status::error(core::StatusCode::InternalError,
                                           "Mosaic ANGLE context reported inconsistent state");
            }
#if defined(__APPLE__)
            if (!info.using_metal) {
                return unsupported("Android GLES context did not initialize ANGLE's Metal renderer");
            }
#endif
        }
    } else if (candidate.config_.api == AndroidGraphicsAPI::Vulkan) {
        if (!MOSAICGraphicsBackendIsAvailable(MOSAICGraphicsBackendMoltenVK) ||
            MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendMoltenVK,
                                               "vkGetInstanceProcAddr") == nullptr) {
            return unsupported("Mosaic staged MoltenVK provider is unavailable for Android Vulkan");
        }
    }

    out = std::move(candidate);
    return core::Status::ok();
}

core::Status AndroidGraphicsSurface::resize(uint32_t width, uint32_t height) {
    if (backend_ == nullptr || config_.windowID == 0 || !validExtent(width, height)) {
        return invalid("Android graphics surface resize is invalid");
    }
    if (width == config_.width && height == config_.height) return core::Status::ok();

    if (config_.api == AndroidGraphicsAPI::OpenGLES) {
        if (angleSurface_ == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Android GLES resize has no ANGLE drawable");
        }
        if (angleContext_ == nullptr) {
            return unsupported(
                "drawable-only EGL surfaces must be recreated by EGL after native-window resize");
        }

        SharedSurfacePtr replacementShared;
        AngleSurfacePtr replacementSurface;
        bool replacementZeroCopy = false;

#if defined(__APPLE__)
        if (zeroCopyBound_ && MOSAICSharedSurfaceTransportAvailable() &&
            MOSAICAngleProviderSupportsIOSurface()) {
            replacementShared.reset(MOSAICSharedIOSurfaceCreate(width, height));
            void* replacementObject = MOSAICSharedIOSurfaceGetObject(replacementShared.get());
            if (replacementShared != nullptr && replacementObject != nullptr) {
                replacementSurface.reset(MOSAICAngleSurfaceCreateWithIOSurface(
                    replacementObject, width, height));
                replacementZeroCopy = replacementSurface != nullptr;
            }
        }
#endif
        if (replacementSurface == nullptr) {
            replacementShared.reset();
            replacementSurface.reset(MOSAICAngleSurfaceCreate(width, height));
            replacementZeroCopy = false;
        }
        if (replacementSurface == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Mosaic ANGLE drawable resize allocation failed");
        }

        if (!MOSAICAngleMakeCurrent(angleContext_.get(), replacementSurface.get(),
                                    replacementSurface.get())) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Mosaic ANGLE could not bind the resized drawable");
        }

        if (replacementZeroCopy && !MOSAICSharedSurfaceTransportBind(
                config_.windowID, replacementShared.get())) {
            // Roll the provider binding back before releasing replacement storage.
            (void)MOSAICAngleMakeCurrent(angleContext_.get(), angleSurface_.get(),
                                         angleSurface_.get());
            return core::Status::error(core::StatusCode::InternalError,
                                       "host rejected the replacement shared surface");
        }

        angleSurface_ = std::move(replacementSurface);
        sharedSurface_ = std::move(replacementShared);
        zeroCopyBound_ = replacementZeroCopy;
        sharedGeneration_ = 0;
    }

    config_.width = width;
    config_.height = height;
    readback_.clear();
    return core::Status::ok();
}

core::Status AndroidGraphicsSurface::makeCurrent() {
    if (config_.api != AndroidGraphicsAPI::OpenGLES ||
        angleContext_ == nullptr || angleSurface_ == nullptr) {
        return unsupported("Android makeCurrent requires a default ANGLE GLES context and drawable");
    }
    return MOSAICAngleMakeCurrent(angleContext_.get(), angleSurface_.get(), angleSurface_.get())
        ? core::Status::ok()
        : core::Status::error(core::StatusCode::InternalError,
                              "Mosaic ANGLE makeCurrent failed");
}

core::Status AndroidGraphicsSurface::clearCurrent() {
    if (config_.api != AndroidGraphicsAPI::OpenGLES) {
        return unsupported("Android clearCurrent is only valid for a GLES surface");
    }
    return MOSAICAngleClearCurrent(MOSAICGraphicsAPIOpenGLES)
        ? core::Status::ok()
        : core::Status::error(core::StatusCode::InternalError,
                              "Mosaic ANGLE clearCurrent failed");
}

void* AndroidGraphicsSurface::resolveSymbol(std::string_view symbol) const noexcept {
    if (symbol.empty() || symbol.find('\0') != std::string_view::npos) return nullptr;
    const std::string name(symbol);
    switch (config_.api) {
        case AndroidGraphicsAPI::OpenGLES:
            return angleSurface_ != nullptr ? MOSAICAngleResolveGLSymbol(name.c_str()) : nullptr;
        case AndroidGraphicsAPI::Vulkan:
            return selection_.mosaicBackend == MOSAICGraphicsBackendMoltenVK
                ? MOSAICGraphicsResolveBackendSymbol(MOSAICGraphicsBackendMoltenVK, name.c_str())
                : nullptr;
        case AndroidGraphicsAPI::PlatformUI:
        case AndroidGraphicsAPI::Raster:
            return nullptr;
    }
    return nullptr;
}

core::Status AndroidGraphicsSurface::presentBGRA(std::span<const uint8_t> pixels,
                                                  uint32_t sourceStride) {
    if (backend_ == nullptr || config_.windowID == 0) {
        return invalid("Android graphics surface is detached");
    }
    return backend_->publishWindowBGRA(config_.windowID, pixels,
                                       config_.width, config_.height, sourceStride,
                                       config_.inputKey,
                                       config_.screenWidth, config_.screenHeight);
}

core::Status AndroidGraphicsSurface::presentGLESReadback(bool ensureDefaultContext) {
    const size_t byteCount = frameByteCount(config_.width, config_.height);
    if (byteCount == 0) {
        return invalid("Android GLES readback size exceeds the bounded SurfaceSlot path");
    }

    using GLReadPixels = void (*)(int32_t, int32_t, int32_t, int32_t,
                                  uint32_t, uint32_t, void*);
    using GLGetError = uint32_t (*)(void);
    auto readPixels = reinterpret_cast<GLReadPixels>(resolveSymbol("glReadPixels"));
    auto getError = reinterpret_cast<GLGetError>(resolveSymbol("glGetError"));
    if (readPixels == nullptr || getError == nullptr) {
        return unsupported("ANGLE GLES readback entry points are unavailable");
    }

    if (ensureDefaultContext) {
        auto status = makeCurrent();
        if (!status) return status;
    }

    readback_.resize(byteCount);
    (void)getError();
    readPixels(0, 0, static_cast<int32_t>(config_.width),
               static_cast<int32_t>(config_.height),
               kGLRGBA, kGLUnsignedByte, readback_.data());
    if (getError() != kGLNoError) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "ANGLE glReadPixels failed while publishing Android SurfaceView");
    }

    for (size_t index = 0; index < readback_.size(); index += 4u) {
        std::swap(readback_[index], readback_[index + 2u]);
    }
    const size_t rowBytes = static_cast<size_t>(config_.width) * 4u;
    std::vector<uint8_t> row(rowBytes);
    for (uint32_t y = 0; y < config_.height / 2u; ++y) {
        uint8_t* top = readback_.data() + static_cast<size_t>(y) * rowBytes;
        uint8_t* bottom = readback_.data() +
            static_cast<size_t>(config_.height - 1u - y) * rowBytes;
        std::copy_n(top, rowBytes, row.data());
        std::copy_n(bottom, rowBytes, top);
        std::copy_n(row.data(), rowBytes, bottom);
    }

    return presentBGRA(readback_, static_cast<uint32_t>(rowBytes));
}

core::Status AndroidGraphicsSurface::presentGLESFrame() {
    if (config_.api != AndroidGraphicsAPI::OpenGLES ||
        angleContext_ == nullptr || angleSurface_ == nullptr) {
        return unsupported("Android GLES presentation requires a default ANGLE context/drawable");
    }
    auto status = makeCurrent();
    if (!status) return status;
    return presentCurrentGLESFrame();
}

core::Status AndroidGraphicsSurface::presentCurrentGLESFrame() {
    if (config_.api != AndroidGraphicsAPI::OpenGLES || angleSurface_ == nullptr) {
        return unsupported("Android GLES presentation requires an ANGLE drawable");
    }

    if (zeroCopyBound_) {
        using GLFinish = void (*)(void);
        using GLGetError = uint32_t (*)(void);
        auto finish = reinterpret_cast<GLFinish>(resolveSymbol("glFinish"));
        auto getError = reinterpret_cast<GLGetError>(resolveSymbol("glGetError"));
        if (finish != nullptr && getError != nullptr) {
            (void)getError();
            finish();
            if (getError() == kGLNoError) {
                ++sharedGeneration_;
                if (sharedGeneration_ == 0) sharedGeneration_ = 1;
                if (MOSAICSharedSurfaceTransportPresent(config_.windowID,
                                                        sharedGeneration_)) {
                    return core::Status::ok();
                }
            }
        }
        // Do not repeatedly hit a dead capability channel. The IOSurface-backed
        // EGL drawable remains valid; readback from it feeds the bounded fallback.
        zeroCopyBound_ = false;
    }

    return presentGLESReadback(false);
}

}  // namespace mosaic::android
