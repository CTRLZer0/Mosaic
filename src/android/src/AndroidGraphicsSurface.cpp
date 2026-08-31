/*
 * Mosaic — Android graphics surface adapter implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Metal-first Android surface routing over Mosaic WindowServer,
 *         AngleProvider, secure shared IOSurface transport and SurfaceSlot.
 * Changelog:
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
    return createInternal(backend, {}, std::move(config), out);
}

core::Status AndroidGraphicsSurface::create(std::shared_ptr<AndroidPlatformBackend> backend,
                                            AndroidGraphicsSurfaceConfig config,
                                            AndroidGraphicsSurface& out) {
    if (!backend) return invalid("Android graphics surface backend owner is null");
    AndroidPlatformBackend& reference = *backend;
    return createInternal(reference, std::move(backend), std::move(config), out);
}

core::Status AndroidGraphicsSurface::createInternal(
    AndroidPlatformBackend& backend,
    std::shared_ptr<AndroidPlatformBackend> owner,
    AndroidGraphicsSurfaceConfig config,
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
        // Zero-copy is capability-gated twice: the process must have a secure
        // host transport and this exact ANGLE build must expose IOSurface-backed
        // pbuffers. Any failure falls back to the established pbuffer/readback.
        if (MOSAICSharedSurfaceTransportAvailable() &&
            MOSAICAngleProviderSupportsIOSurface()) {
            candidate.sharedSurface_.reset(MOSAICSharedIOSurfaceCreate(
                candidate.config_.width, candidate.config_.height));
            void* iosurface = MOSAICSharedIOSurfaceGetObject(candidate.sharedSurface_.get());
            if (candidate.sharedSurface_ != nullptr && iosurface != nullptr) {
                candidate.angleContext_.reset(MOSAICAngleContextCreateWithIOSurface(
                    MOSAICGraphicsAPIOpenGLES, nullptr, iosurface,
                    candidate.config_.width, candidate.config_.height));
                MOSAICAngleContextInfo info{};
                const bool validContext = candidate.angleContext_ != nullptr &&
                    MOSAICAngleContextGetInfo(candidate.angleContext_.get(), &info) &&
                    info.guest_api == MOSAICGraphicsAPIOpenGLES && info.has_surface &&
                    info.external_iosurface && info.using_metal;
                if (validContext && MOSAICSharedSurfaceTransportBind(
                        candidate.config_.windowID, candidate.sharedSurface_.get())) {
                    candidate.zeroCopyBound_ = true;
                } else {
                    candidate.angleContext_.reset();
                    candidate.sharedSurface_.reset();
                }
            }
        }
#endif

        if (candidate.angleContext_ == nullptr) {
            candidate.angleContext_.reset(MOSAICAngleContextCreate(
                MOSAICGraphicsAPIOpenGLES, nullptr,
                candidate.config_.width, candidate.config_.height));
        }
        if (candidate.angleContext_ == nullptr) {
            return unsupported("Mosaic ANGLE provider could not create the Android GLES context");
        }

        MOSAICAngleContextInfo info{};
        if (!MOSAICAngleContextGetInfo(candidate.angleContext_.get(), &info) ||
            info.guest_api != MOSAICGraphicsAPIOpenGLES || !info.has_surface) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Mosaic ANGLE context reported inconsistent state");
        }
#if defined(__APPLE__)
        if (!info.using_metal) {
            return unsupported("Android GLES context did not initialize ANGLE's Metal renderer");
        }
#endif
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
        if (angleContext_ == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Android GLES resize has no ANGLE context");
        }

        if (zeroCopyBound_) {
#if defined(__APPLE__)
            if (!MOSAICSharedSurfaceTransportAvailable()) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "Android zero-copy surface transport is unavailable during resize");
            }
            SharedSurfacePtr replacement(MOSAICSharedIOSurfaceCreate(width, height));
            void* replacementObject = MOSAICSharedIOSurfaceGetObject(replacement.get());
            if (replacement == nullptr || replacementObject == nullptr) {
                return core::Status::error(core::StatusCode::InternalError,
                                           "Android zero-copy IOSurface resize allocation failed");
            }

            const uint32_t oldWidth = config_.width;
            const uint32_t oldHeight = config_.height;
            void* oldObject = MOSAICSharedIOSurfaceGetObject(sharedSurface_.get());
            if (!MOSAICAngleContextReplaceIOSurface(angleContext_.get(), replacementObject,
                                                     width, height)) {
                return core::Status::error(core::StatusCode::InternalError,
                                           "ANGLE could not bind the replacement IOSurface");
            }
            if (!MOSAICSharedSurfaceTransportBind(config_.windowID, replacement.get())) {
                if (oldObject != nullptr && MOSAICAngleContextReplaceIOSurface(
                        angleContext_.get(), oldObject, oldWidth, oldHeight)) {
                    (void)MOSAICSharedSurfaceTransportBind(config_.windowID,
                                                           sharedSurface_.get());
                    return core::Status::error(core::StatusCode::InternalError,
                                               "host rejected the replacement shared surface");
                }
                // Rollback itself failed: retain the replacement because ANGLE
                // now references it. Report failure without creating a UAF.
                sharedSurface_ = std::move(replacement);
                config_.width = width;
                config_.height = height;
                sharedGeneration_ = 0;
                return core::Status::error(core::StatusCode::InternalError,
                                           "shared surface resize failed after ANGLE replacement");
            }
            sharedSurface_ = std::move(replacement);
            sharedGeneration_ = 0;
#else
            return unsupported("Android zero-copy surface resize requires Apple IOSurface");
#endif
        } else if (!MOSAICAngleContextResize(angleContext_.get(), width, height)) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Mosaic ANGLE surface resize failed");
        }
    }

    config_.width = width;
    config_.height = height;
    readback_.clear();
    return core::Status::ok();
}

core::Status AndroidGraphicsSurface::makeCurrent() {
    if (config_.api != AndroidGraphicsAPI::OpenGLES || angleContext_ == nullptr) {
        return unsupported("Android makeCurrent is only valid for an ANGLE GLES surface");
    }
    return MOSAICAngleContextMakeCurrent(angleContext_.get())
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
            return angleContext_ != nullptr ? MOSAICAngleResolveGLSymbol(name.c_str()) : nullptr;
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

core::Status AndroidGraphicsSurface::presentGLESReadback() {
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

    auto status = makeCurrent();
    if (!status) return status;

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
    if (config_.api != AndroidGraphicsAPI::OpenGLES || angleContext_ == nullptr) {
        return unsupported("Android GLES presentation requires an ANGLE surface");
    }

    if (zeroCopyBound_) {
        auto status = makeCurrent();
        if (!status) return status;

        using GLFinish = void (*)(void);
        using GLGetError = uint32_t (*)(void);
        auto finish = reinterpret_cast<GLFinish>(resolveSymbol("glFinish"));
        auto getError = reinterpret_cast<GLGetError>(resolveSymbol("glGetError"));
        if (finish != nullptr && getError != nullptr) {
            (void)getError();
            // Pixel storage is already shared. glFinish is only the first safe
            // cross-process visibility fence; it performs no readback/copy.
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
        // A dead/transient capability channel must not turn a rendered frame
        // into data loss. Readback remains a bounded compatibility fallback.
        return presentGLESReadback();
    }

    return presentGLESReadback();
}

}  // namespace mosaic::android
