/*
 * Mosaic — native Qt platform backend for iOS/iPadOS runners.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Architecture note:
 *   The QPA shape is intentionally small and follows the same decomposition as
 *   permissively licensed qpagbm (BSD-3-Clause): integration, screen, window,
 *   backing store and OpenGL context are separate QPA objects. No qpagbm source
 *   is copied verbatim. See third_party/licenses/qpagbm-LICENSE.
 *
 * Module: Qt 6.x QPlatformIntegration implementation that bypasses qcocoa and
 * talks directly to Mosaic presentation/graphics primitives.
 */

#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

#include <QtCore/QAbstractEventDispatcher>
#include <QtCore/QByteArray>
#include <QtCore/QDebug>
#include <QtCore/QSize>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#include <QtGui/QOpenGLContext>
#include <QtGui/QSurfaceFormat>
#include <QtGui/QWindow>

#include <qpa/qplatformbackingstore.h>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformintegrationplugin.h>
#include <qpa/qplatformoffscreensurface.h>
#include <qpa/qplatformopenglcontext.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qwindowsysteminterface.h>

#include <private/qeventdispatcher_cf_p.h>

namespace {

using ResolveBackendSymbolFn = void* (*)(uint32_t, const char*);
using RankBackendsFn = int (*)(const void*, uint32_t*, uint32_t, uint32_t*);

constexpr uint32_t kBackendANGLE = 1;
constexpr uint32_t kAPIOpenGL = 1u << 1u;

struct GraphicsRequirements {
    uint32_t guestAPI;
    uint32_t excludedBackends;
    uint8_t presentation;
    uint8_t offscreen;
    uint8_t compute;
    uint8_t sharedContexts;
    uint8_t externalMemory;
    uint8_t allowTranslation;
    uint8_t allowSoftware;
    uint8_t allowHeadless;
};

ResolveBackendSymbolFn resolveBackendSymbol() {
    static ResolveBackendSymbolFn fn = reinterpret_cast<ResolveBackendSymbolFn>(
        dlsym(RTLD_DEFAULT, "MOSAICGraphicsResolveBackendSymbol"));
    return fn;
}

RankBackendsFn rankBackends() {
    static RankBackendsFn fn = reinterpret_cast<RankBackendsFn>(
        dlsym(RTLD_DEFAULT, "MOSAICGraphicsRankBackendsForProcess"));
    return fn;
}

void* graphicsSymbol(uint32_t backend, const char* symbol) {
    const auto resolver = resolveBackendSymbol();
    return resolver != nullptr ? resolver(backend, symbol) : nullptr;
}

bool angleIsRankedForOpenGL() {
    const auto rank = rankBackends();
    if (rank == nullptr) return graphicsSymbol(kBackendANGLE, "eglInitialize") != nullptr;
    GraphicsRequirements requirements{};
    requirements.guestAPI = kAPIOpenGL;
    requirements.presentation = 1;
    requirements.offscreen = 1;
    requirements.sharedContexts = 1;
    requirements.allowTranslation = 1;
    uint32_t backends[8]{};
    uint32_t count = 0;
    if (!rank(&requirements, backends, 8, &count)) return false;
    const uint32_t bounded = std::min<uint32_t>(count, 8);
    for (uint32_t i = 0; i < bounded; ++i) {
        if (backends[i] == kBackendANGLE) return true;
    }
    return false;
}

QString frameKey() {
    const char* raw = std::getenv("MOSAIC_GUEST_FRAME_KEY");
    return raw != nullptr && raw[0] != '\0'
        ? QString::fromUtf8(raw)
        : QStringLiteral("qt-qpa");
}

int envInt(const char* name, int fallback, int minimum, int maximum) {
    const char* raw = std::getenv(name);
    if (raw == nullptr || raw[0] == '\0') return fallback;
    char* end = nullptr;
    const long value = std::strtol(raw, &end, 10);
    if (end == raw || *end != '\0') return fallback;
    return static_cast<int>(std::clamp<long>(value, minimum, maximum));
}

qreal envScale() {
    const char* raw = std::getenv("MOSAIC_QT_SCREEN_SCALE");
    if (raw == nullptr || raw[0] == '\0') return 1.0;
    char* end = nullptr;
    const double value = std::strtod(raw, &end);
    if (end == raw || *end != '\0' || !std::isfinite(value)) return 1.0;
    return std::clamp(value, 0.5, 4.0);
}

class IOSurfacePublisher {
public:
    IOSurfacePublisher() = default;
    IOSurfacePublisher(const IOSurfacePublisher&) = delete;
    IOSurfacePublisher& operator=(const IOSurfacePublisher&) = delete;

    ~IOSurfacePublisher() {
        for (auto& surface : surfaces_) {
            if (surface != nullptr) CFRelease(surface);
        }
    }

    bool publish(const QImage& source) {
        if (source.isNull() || source.width() <= 0 || source.height() <= 0) return false;
        QImage image = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (!ensure(image.width(), image.height())) return false;
        index_ = (index_ + 1u) & 1u;
        IOSurfaceRef surface = surfaces_[index_];
        if (surface == nullptr || IOSurfaceLock(surface, 0, nullptr) != kIOReturnSuccess) return false;

        auto* destination = static_cast<uint8_t*>(IOSurfaceGetBaseAddress(surface));
        const size_t destinationStride = IOSurfaceGetBytesPerRow(surface);
        const size_t rowBytes = static_cast<size_t>(image.width()) * 4u;
        for (int y = 0; y < image.height(); ++y) {
            std::memcpy(destination + static_cast<size_t>(y) * destinationStride,
                        image.constScanLine(y), rowBytes);
        }
        IOSurfaceUnlock(surface, 0, nullptr);
        publishID(IOSurfaceGetID(surface), image.width(), image.height());
        return true;
    }

    bool publishRGBA(const uint8_t* rgba, int width, int height) {
        if (rgba == nullptr || width <= 0 || height <= 0 || !ensure(width, height)) return false;
        index_ = (index_ + 1u) & 1u;
        IOSurfaceRef surface = surfaces_[index_];
        if (surface == nullptr || IOSurfaceLock(surface, 0, nullptr) != kIOReturnSuccess) return false;
        auto* destination = static_cast<uint8_t*>(IOSurfaceGetBaseAddress(surface));
        const size_t destinationStride = IOSurfaceGetBytesPerRow(surface);
        const size_t sourceStride = static_cast<size_t>(width) * 4u;
        for (int y = 0; y < height; ++y) {
            const uint8_t* source = rgba + static_cast<size_t>(height - 1 - y) * sourceStride;
            uint8_t* row = destination + static_cast<size_t>(y) * destinationStride;
            for (int x = 0; x < width; ++x) {
                row[x * 4 + 0] = source[x * 4 + 2];
                row[x * 4 + 1] = source[x * 4 + 1];
                row[x * 4 + 2] = source[x * 4 + 0];
                row[x * 4 + 3] = source[x * 4 + 3];
            }
        }
        IOSurfaceUnlock(surface, 0, nullptr);
        publishID(IOSurfaceGetID(surface), width, height);
        return true;
    }

private:
    bool ensure(int width, int height) {
        if (width == width_ && height == height_ && surfaces_[0] != nullptr && surfaces_[1] != nullptr)
            return true;
        for (auto& surface : surfaces_) {
            if (surface != nullptr) {
                CFRelease(surface);
                surface = nullptr;
            }
        }
        width_ = width;
        height_ = height;
        NSDictionary* properties = @{
            (__bridge NSString*)kIOSurfaceWidth: @(width),
            (__bridge NSString*)kIOSurfaceHeight: @(height),
            (__bridge NSString*)kIOSurfaceBytesPerElement: @4,
            (__bridge NSString*)kIOSurfaceBytesPerRow: @(static_cast<size_t>(width) * 4u),
            (__bridge NSString*)kIOSurfaceAllocSize: @(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u),
            (__bridge NSString*)kIOSurfacePixelFormat: @((uint32_t)0x42475241),
            (__bridge NSString*)kIOSurfaceIsGlobal: @YES,
        };
        for (auto& surface : surfaces_) {
            surface = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
            if (surface == nullptr) return false;
        }
        return true;
    }

    static void publishID(IOSurfaceID id, int width, int height) {
        const QByteArray key = frameKey().toUtf8();
        std::fprintf(stdout, "__MOSAIC_METAL_SURFACE__%u,%d,%d,%s\n",
                     static_cast<unsigned int>(id), width, height, key.constData());
        std::fflush(stdout);
    }

    std::array<IOSurfaceRef, 2> surfaces_{{nullptr, nullptr}};
    int width_ = 0;
    int height_ = 0;
    unsigned index_ = 0;
};

class MosaicScreen final : public QPlatformScreen {
public:
    QRect geometry() const override {
        return QRect(0, 0,
                     envInt("MOSAIC_QT_SCREEN_WIDTH", 1194, 64, 16384),
                     envInt("MOSAIC_QT_SCREEN_HEIGHT", 834, 64, 16384));
    }
    QRect availableGeometry() const override { return geometry(); }
    int depth() const override { return 32; }
    QImage::Format format() const override { return QImage::Format_ARGB32_Premultiplied; }
    qreal devicePixelRatio() const override { return envScale(); }
    QString name() const override { return QStringLiteral("Mosaic Display"); }
    QSizeF physicalSize() const override {
        const auto pixels = geometry().size();
        constexpr qreal dpi = 132.0;
        return QSizeF(pixels.width() / dpi * 25.4, pixels.height() / dpi * 25.4);
    }
};

class MosaicWindow final : public QPlatformWindow {
public:
    explicit MosaicWindow(QWindow* window) : QPlatformWindow(window) {
        QRect initial = window->geometry();
        if (!initial.isValid() || initial.isEmpty()) initial = QRect(0, 0, 800, 600);
        QPlatformWindow::setGeometry(initial);
    }

    void setGeometry(const QRect& rect) override {
        const QRect bounded(rect.x(), rect.y(), std::max(1, rect.width()), std::max(1, rect.height()));
        if (bounded == geometry()) return;
        QPlatformWindow::setGeometry(bounded);
        destroyEGLSurface();
        QWindowSystemInterface::handleGeometryChange(window(), bounded);
        QWindowSystemInterface::handleExposeEvent(window(), QRegion(QRect(QPoint(), bounded.size())));
    }

    void setVisible(bool visible) override {
        QPlatformWindow::setVisible(visible);
        if (visible) {
            QWindowSystemInterface::handleExposeEvent(window(), QRegion(QRect(QPoint(), geometry().size())));
        } else {
            QWindowSystemInterface::handleExposeEvent(window(), QRegion());
        }
    }

    void requestActivateWindow() override {
        QPlatformWindow::requestActivateWindow();
        QWindowSystemInterface::handleFocusWindowChanged(window(), Qt::ActiveWindowFocusReason);
    }

    WId winId() const override { return static_cast<WId>(reinterpret_cast<uintptr_t>(this)); }
    IOSurfacePublisher& publisher() { return publisher_; }

    using EGLDisplay = void*;
    using EGLConfig = void*;
    using EGLSurface = void*;
    EGLSurface ensureEGLSurface(EGLDisplay display, EGLConfig config,
                                void* (*createPbuffer)(EGLDisplay, EGLConfig, const int*)) {
        if (eglSurface_ != nullptr) return eglSurface_;
        const int attributes[] = {0x3057, std::max(1, geometry().width()),
                                  0x3056, std::max(1, geometry().height()), 0x3038};
        eglSurface_ = createPbuffer(display, config, attributes);
        return eglSurface_;
    }
    void releaseEGLSurface(EGLDisplay display, int (*destroySurface)(EGLDisplay, EGLSurface)) {
        if (eglSurface_ != nullptr && destroySurface != nullptr) destroySurface(display, eglSurface_);
        eglSurface_ = nullptr;
    }

private:
    void destroyEGLSurface() { eglSurface_ = nullptr; }
    IOSurfacePublisher publisher_;
    EGLSurface eglSurface_ = nullptr;
};

class MosaicBackingStore final : public QPlatformBackingStore {
public:
    explicit MosaicBackingStore(QWindow* window) : QPlatformBackingStore(window) {}

    QPaintDevice* paintDevice() override { return &image_; }

    void resize(const QSize& size, const QRegion&) override {
        const QSize bounded(std::max(1, size.width()), std::max(1, size.height()));
        if (image_.size() != bounded) {
            image_ = QImage(bounded, QImage::Format_ARGB32_Premultiplied);
            image_.fill(Qt::transparent);
        }
    }

    void flush(QWindow* window, const QRegion&, const QPoint&) override {
        if (window == nullptr || image_.isNull()) return;
        auto* platformWindow = dynamic_cast<MosaicWindow*>(window->handle());
        if (platformWindow != nullptr) platformWindow->publisher().publish(image_);
    }

private:
    QImage image_;
};

class MosaicOffscreenSurface final : public QPlatformOffscreenSurface {
public:
    explicit MosaicOffscreenSurface(QOffscreenSurface* surface) : QPlatformOffscreenSurface(surface) {}
    bool isValid() const override { return true; }
    QSurfaceFormat format() const override { return offscreenSurface()->requestedFormat(); }
};

class MosaicOpenGLContext final : public QPlatformOpenGLContext {
public:
    using EGLBoolean = unsigned int;
    using EGLenum = unsigned int;
    using EGLint = int;
    using EGLDisplay = void*;
    using EGLConfig = void*;
    using EGLContext = void*;
    using EGLSurface = void*;

    explicit MosaicOpenGLContext(QOpenGLContext* requested)
        : requestedFormat_(requested != nullptr ? requested->format() : QSurfaceFormat()) {
        if (!angleIsRankedForOpenGL()) return;
        load();
        if (!complete()) return;
        display_ = eglGetDisplay_(nullptr);
        if (display_ == nullptr || !eglInitialize_(display_, nullptr, nullptr)) return;
        const EGLint configAttributes[] = {
            0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3021, 8,
            0x3025, 24, 0x3026, 8, 0x3040, 0x00000040, 0x3038
        };
        EGLint count = 0;
        if (!eglChooseConfig_(display_, configAttributes, &config_, 1, &count) || count < 1) return;
        EGLContext share = nullptr;
        if (requested != nullptr && requested->shareHandle() != nullptr) {
            if (auto* other = dynamic_cast<MosaicOpenGLContext*>(requested->shareHandle())) share = other->context_;
        }
        const EGLint contextAttributes[] = {0x3098, 3, 0x3038};
        context_ = eglCreateContext_(display_, config_, share, contextAttributes);
        valid_ = context_ != nullptr;
    }

    ~MosaicOpenGLContext() override {
        if (display_ != nullptr && context_ != nullptr && eglDestroyContext_ != nullptr)
            eglDestroyContext_(display_, context_);
    }

    QSurfaceFormat format() const override { return requestedFormat_; }
    bool isValid() const override { return valid_; }

    bool makeCurrent(QPlatformSurface* surface) override {
        auto* windowSurface = dynamic_cast<MosaicWindow*>(surface);
        if (!valid_ || windowSurface == nullptr) return false;
        EGLSurface eglSurface = windowSurface->ensureEGLSurface(display_, config_, eglCreatePbufferSurface_);
        if (eglSurface == nullptr) return false;
        currentWindow_ = windowSurface;
        currentSurface_ = eglSurface;
        return eglMakeCurrent_(display_, eglSurface, eglSurface, context_) != 0;
    }

    void doneCurrent() override {
        if (eglMakeCurrent_ != nullptr) eglMakeCurrent_(display_, nullptr, nullptr, nullptr);
        currentWindow_ = nullptr;
        currentSurface_ = nullptr;
    }

    void swapBuffers(QPlatformSurface*) override {
        if (!valid_ || currentWindow_ == nullptr || currentSurface_ == nullptr) return;
        eglSwapBuffers_(display_, currentSurface_);
        const QSize size = currentWindow_->geometry().size();
        if (size.width() <= 0 || size.height() <= 0 || glReadPixels_ == nullptr) return;
        const size_t bytes = static_cast<size_t>(size.width()) * static_cast<size_t>(size.height()) * 4u;
        if (bytes > 256u * 1024u * 1024u) return;
        readback_.resize(bytes);
        glReadPixels_(0, 0, size.width(), size.height(), 0x1908, 0x1401, readback_.data());
        currentWindow_->publisher().publishRGBA(readback_.data(), size.width(), size.height());
    }

    QFunctionPointer getProcAddress(const char* procName) override {
        if (procName == nullptr || eglGetProcAddress_ == nullptr) return nullptr;
        return reinterpret_cast<QFunctionPointer>(eglGetProcAddress_(procName));
    }

private:
    void load() {
#define LOAD_EGL(name) name##_ = reinterpret_cast<decltype(name##_)>(graphicsSymbol(kBackendANGLE, #name))
        LOAD_EGL(eglGetDisplay);
        LOAD_EGL(eglInitialize);
        LOAD_EGL(eglChooseConfig);
        LOAD_EGL(eglCreateContext);
        LOAD_EGL(eglDestroyContext);
        LOAD_EGL(eglCreatePbufferSurface);
        LOAD_EGL(eglDestroySurface);
        LOAD_EGL(eglMakeCurrent);
        LOAD_EGL(eglSwapBuffers);
        LOAD_EGL(eglGetProcAddress);
#undef LOAD_EGL
        if (eglGetProcAddress_ != nullptr) {
            glReadPixels_ = reinterpret_cast<decltype(glReadPixels_)>(eglGetProcAddress_("glReadPixels"));
        }
    }

    bool complete() const {
        return eglGetDisplay_ && eglInitialize_ && eglChooseConfig_ && eglCreateContext_ &&
               eglDestroyContext_ && eglCreatePbufferSurface_ && eglDestroySurface_ &&
               eglMakeCurrent_ && eglSwapBuffers_ && eglGetProcAddress_;
    }

    EGLDisplay (*eglGetDisplay_)(void*) = nullptr;
    EGLBoolean (*eglInitialize_)(EGLDisplay, EGLint*, EGLint*) = nullptr;
    EGLBoolean (*eglChooseConfig_)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*) = nullptr;
    EGLContext (*eglCreateContext_)(EGLDisplay, EGLConfig, EGLContext, const EGLint*) = nullptr;
    EGLBoolean (*eglDestroyContext_)(EGLDisplay, EGLContext) = nullptr;
    EGLSurface (*eglCreatePbufferSurface_)(EGLDisplay, EGLConfig, const EGLint*) = nullptr;
    EGLBoolean (*eglDestroySurface_)(EGLDisplay, EGLSurface) = nullptr;
    EGLBoolean (*eglMakeCurrent_)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = nullptr;
    EGLBoolean (*eglSwapBuffers_)(EGLDisplay, EGLSurface) = nullptr;
    void* (*eglGetProcAddress_)(const char*) = nullptr;
    void (*glReadPixels_)(int, int, int, int, unsigned int, unsigned int, void*) = nullptr;

    QSurfaceFormat requestedFormat_;
    EGLDisplay display_ = nullptr;
    EGLConfig config_ = nullptr;
    EGLContext context_ = nullptr;
    EGLSurface currentSurface_ = nullptr;
    MosaicWindow* currentWindow_ = nullptr;
    bool valid_ = false;
    std::vector<uint8_t> readback_;
};

class MosaicIntegration final : public QPlatformIntegration {
public:
    void initialize() override {
        screen_ = new MosaicScreen;
        QWindowSystemInterface::handleScreenAdded(screen_, true);
        qInfo() << "Mosaic Qt QPA active" << QT_VERSION_STR
                << "ANGLE" << angleIsRankedForOpenGL();
    }

    void destroy() override {
        if (screen_ != nullptr) {
            QWindowSystemInterface::handleScreenRemoved(screen_);
            screen_ = nullptr;
        }
    }

    bool hasCapability(Capability capability) const override {
        switch (capability) {
            case OpenGL:
            case RasterGLSurface:
                return angleIsRankedForOpenGL();
            case ThreadedPixmaps:
            case MultipleWindows:
            case ApplicationState:
                return true;
            case ThreadedOpenGL:
                return false;
            default:
                return QPlatformIntegration::hasCapability(capability);
        }
    }

    QPlatformWindow* createPlatformWindow(QWindow* window) const override {
        return new MosaicWindow(window);
    }

    QPlatformBackingStore* createPlatformBackingStore(QWindow* window) const override {
        return new MosaicBackingStore(window);
    }

    QPlatformOffscreenSurface* createPlatformOffscreenSurface(QOffscreenSurface* surface) const override {
        return new MosaicOffscreenSurface(surface);
    }

    QPlatformOpenGLContext* createPlatformOpenGLContext(QOpenGLContext* context) const override {
        auto* result = new MosaicOpenGLContext(context);
        if (!result->isValid()) {
            delete result;
            return nullptr;
        }
        return result;
    }

    QAbstractEventDispatcher* createEventDispatcher() const override {
        return new QEventDispatcherCoreFoundation;
    }

private:
    mutable MosaicScreen* screen_ = nullptr;
};

class MosaicIntegrationPlugin final : public QPlatformIntegrationPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "metadata.json")
public:
    QPlatformIntegration* create(const QString& system, const QStringList&) override {
        if (system.compare(QStringLiteral("mosaic"), Qt::CaseInsensitive) == 0)
            return new MosaicIntegration;
        return nullptr;
    }
};

}  // namespace

#include "MosaicQtQPA.moc"
