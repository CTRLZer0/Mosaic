/*
 * Mosaic — native Qt QPA backend
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: exact-minor Qt 6.5–6.11 platform backend that bypasses qcocoa,
 * publishes independent Qt top-level IOSurfaces to Mosaic, and reuses Mosaic's
 * coherent OpenGL context provider. The QPA structure is informed by
 * uwerat/qpagbm (BSD-3); the retained notice is in
 * third_party/licenses/qpagbm-LICENSE.
 *
 * This file is intentionally built against the exact guest Qt minor. QPA is a
 * private ABI and must never be treated as cross-minor stable.
 * Changelog:
 * - 2026-08-31 — publish BGRA app-group surface slots for WindowServer; IOSurface is optional.
 * - 2026-08-31 — set the backing-store devicePixelRatio so QWidget paints the full Retina buffer.
 * - 2026-08-31 — keep offscreen GL default framebuffers at window size instead of shrinking to 1x1.
 * - 2026-08-31 — composite QOpenGLWidget framebuffers into raster IOSurfaces without Qt's desktop-GL RHI compositor.
 * - 2026-08-30 — route OpenGL swaps through the same per-QWindow IOSurface compositor as raster backing stores.
 */
#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include "MosaicQtInputPump.h"

#include <mosaic/core/SurfaceSlot.h>
#include <mosaic/graphics/GraphicsBackendC.h>

#include <QtCore/QAbstractEventDispatcher>
#include <QtCore/QByteArray>
#include <QtCore/QEvent>
#include <QtCore/QEventLoop>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QMetaObject>
#include <QtCore/QMimeData>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QTimer>
#include <QtCore/QUrl>
#include <QtCore/QVariant>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QGuiApplication>
#include <QtGui/QImage>
#ifndef QT_NO_OPENGL
#include <QtGui/QOpenGLContext>
#endif
#include <QtGui/QPainter>
#include <QtGui/QPalette>
#include <QtGui/QScreen>
#include <QtGui/QSurface>
#include <QtGui/QWindow>
#include <QtGui/private/qcoretextfontdatabase_p.h>
#include <QtGui/private/qeventdispatcher_cf_p.h>
#include <QtGui/private/qfontengine_coretext_p.h>
#include <QtGui/private/qwindow_p.h>
#include <QtGui/rhi/qrhi.h>
#include <CoreText/CoreText.h>
#include <qpa/qplatformbackingstore.h>
#include <qpa/qplatformclipboard.h>
#include <qpa/qplatformdialoghelper.h>
#include <qpa/qplatforminputcontext.h>
#include <qpa/qplatformintegration.h>
#include <qpa/qplatformintegrationplugin.h>
#include <qpa/qplatformnativeinterface.h>
#include <qpa/qplatformoffscreensurface.h>
#include <qpa/qplatformopenglcontext.h>
#include <qpa/qplatformscreen.h>
#include <qpa/qplatformservices.h>
#include <qpa/qplatformtheme.h>
#include <qpa/qplatformwindow.h>
#include <qpa/qwindowsysteminterface.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <memory>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

QT_BEGIN_NAMESPACE

namespace {

constexpr int kDefaultWidth = 1194;
constexpr int kDefaultHeight = 834;
constexpr int kMaximumExtent = 8192;
constexpr uint32_t kPfaDoubleBuffer = 5;
constexpr uint32_t kPfaColorSize = 8;
constexpr uint32_t kPfaAlphaSize = 11;
constexpr uint32_t kPfaDepthSize = 12;
constexpr uint32_t kPfaStencilSize = 13;
constexpr uint32_t kPfaAccelerated = 73;
constexpr uint32_t kPfaOpenGLProfile = 99;
constexpr uint32_t kProfile32Core = 0x3200;

struct WindowRecord {
    QPointer<QWindow> window;
    uint64_t id = 0;
};

std::vector<WindowRecord> gWindowStack;
uint64_t gNextWindowID = 1;

int boundedDimension(const char* name, int fallback) {
    const char* raw = std::getenv(name);
    if (raw == nullptr || raw[0] == '\0') return fallback;
    char* end = nullptr;
    const long value = std::strtol(raw, &end, 10);
    return end != raw && *end == '\0' && value > 0 && value <= kMaximumExtent
        ? static_cast<int>(value) : fallback;
}

qreal configuredScale() {
    const char* raw = std::getenv("MOSAIC_QT_DEVICE_PIXEL_RATIO");
    if (raw == nullptr || raw[0] == '\0') return 2.0;
    char* end = nullptr;
    const double value = std::strtod(raw, &end);
    return end != raw && *end == '\0' && std::isfinite(value) && value >= 1.0 && value <= 4.0
        ? value : 2.0;
}

NSString* safeFrameKey() {
    const char* raw = std::getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* value = raw != nullptr ? [NSString stringWithUTF8String:raw] : nil;
    if (value.length == 0) value = [NSString stringWithFormat:@"pid-%d", getpid()];
    static NSCharacterSet* allowed;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        allowed = [NSCharacterSet characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    });
    if ([value rangeOfCharacterFromSet:allowed.invertedSet].location != NSNotFound) return @"qt";
    return value;
}

void purgeDeadWindows() {
    gWindowStack.erase(
        std::remove_if(gWindowStack.begin(), gWindowStack.end(),
                       [](const WindowRecord& record) { return record.window.isNull(); }),
        gWindowStack.end());
}

auto windowRecord(QWindow* window) {
    purgeDeadWindows();
    return std::find_if(gWindowStack.begin(), gWindowStack.end(),
                        [window](const WindowRecord& record) { return record.window == window; });
}

uint64_t windowIDFor(QWindow* window) {
    if (window == nullptr) return 0;
    auto iterator = windowRecord(window);
    if (iterator != gWindowStack.end()) return iterator->id;
    uint64_t id = gNextWindowID++;
    if (id == 0) id = gNextWindowID++;
    gWindowStack.push_back(WindowRecord{QPointer<QWindow>(window), id});
    return id;
}

int windowStackOrder(const QWindow* window) {
    purgeDeadWindows();
    const auto iterator = std::find_if(
        gWindowStack.begin(), gWindowStack.end(),
        [window](const WindowRecord& record) { return record.window.data() == window; });
    return iterator == gWindowStack.end()
        ? 0 : static_cast<int>(std::distance(gWindowStack.begin(), iterator));
}

void registerWindow(QWindow* window) {
    (void)windowIDFor(window);
}

void unregisterWindow(QWindow* window) {
    MosaicQtReleaseWindowGrabs(window);
    gWindowStack.erase(
        std::remove_if(gWindowStack.begin(), gWindowStack.end(),
                       [window](const WindowRecord& record) {
                           return record.window.isNull() || record.window == window;
                       }),
        gWindowStack.end());
}

void moveWindowToFront(QWindow* window) {
    if (window == nullptr) return;
    (void)windowIDFor(window);
    auto iterator = windowRecord(window);
    if (iterator == gWindowStack.end() || std::next(iterator) == gWindowStack.end()) return;
    WindowRecord record = *iterator;
    gWindowStack.erase(iterator);
    gWindowStack.push_back(record);
}

void moveWindowToBack(QWindow* window) {
    if (window == nullptr) return;
    (void)windowIDFor(window);
    auto iterator = windowRecord(window);
    if (iterator == gWindowStack.end() || iterator == gWindowStack.begin()) return;
    WindowRecord record = *iterator;
    gWindowStack.erase(iterator);
    gWindowStack.insert(gWindowStack.begin(), record);
}

QWindow* topStackWindow() {
    purgeDeadWindows();
    for (auto iterator = gWindowStack.crbegin(); iterator != gWindowStack.crend(); ++iterator) {
        QWindow* window = iterator->window.data();
        if (window == nullptr || !window->isVisible() ||
            window->flags().testFlag(Qt::WindowTransparentForInput)) {
            continue;
        }
        return window;
    }
    return nullptr;
}

QWindow* stackWindowAt(const QPointF& globalPosition) {
    purgeDeadWindows();
    const QPoint point = globalPosition.toPoint();
    for (auto iterator = gWindowStack.crbegin(); iterator != gWindowStack.crend(); ++iterator) {
        QWindow* window = iterator->window.data();
        if (window == nullptr || !window->isVisible() ||
            window->flags().testFlag(Qt::WindowTransparentForInput)) {
            continue;
        }
        if (window->geometry().contains(point)) return window;
    }
    return topStackWindow();
}

bool windowAcceptsActivation(QWindow* window) {
    if (window == nullptr || window->flags().testFlag(Qt::WindowDoesNotAcceptFocus)) return false;
    switch (window->type()) {
        case Qt::Popup:
        case Qt::ToolTip:
        case Qt::SplashScreen:
            return false;
        default:
            return true;
    }
}

void announceWindowSurfaceID(IOSurfaceID surfaceID,
                             QWindow* window,
                             int surfaceWidth,
                             int surfaceHeight,
                             bool alive = true) {
    if (window == nullptr) return;
    const QRect geometry = window->geometry();
    const QRect screenGeometry = window->screen() != nullptr
        ? window->screen()->geometry()
        : QRect(0, 0, boundedDimension("MOSAIC_QT_SCREEN_WIDTH", kDefaultWidth),
                       boundedDimension("MOSAIC_QT_SCREEN_HEIGHT", kDefaultHeight));
    const auto windowID = static_cast<unsigned long long>(windowIDFor(window));
    std::fprintf(stdout,
        "__MOSAIC_QT_WINDOW_SURFACE__%u,%d,%d,%s,%llu,%d,%d,%d,%d,%d,%d,%d,%d,%d\n",
        static_cast<unsigned int>(surfaceID), surfaceWidth, surfaceHeight, safeFrameKey().UTF8String,
        windowID, geometry.x(), geometry.y(), geometry.width(), geometry.height(),
        windowStackOrder(window), window->isVisible() ? 1 : 0, alive ? 1 : 0,
        screenGeometry.width(), screenGeometry.height());
    std::fflush(stdout);
}

void announceWindowSurface(IOSurfaceRef surface,
                           QWindow* window,
                           int surfaceWidth,
                           int surfaceHeight,
                           bool alive = true) {
    announceWindowSurfaceID(surface != nullptr ? IOSurfaceGetID(surface) : 0,
                            window, surfaceWidth, surfaceHeight, alive);
}

void announceWindowStackMetadata() {
    purgeDeadWindows();
    for (const WindowRecord& record : gWindowStack) {
        if (QWindow* window = record.window.data())
            announceWindowSurface(nullptr, window, 0, 0, true);
    }
}

NSURL* surfaceSlotDirectory() {
    const char* group = std::getenv("MOSAIC_RUNNER_APP_GROUP");
    NSString* groupId = group != nullptr ? [NSString stringWithUTF8String:group] : nil;
    NSURL* root = groupId.length > 0
        ? [NSFileManager.defaultManager containerURLForSecurityApplicationGroupIdentifier:groupId]
        : nil;
    if (root == nil) return [NSURL fileURLWithPath:NSTemporaryDirectory() isDirectory:YES];
    NSURL* directory = [root URLByAppendingPathComponent:@"MosaicRunner/surfaces" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                           withIntermediateDirectories:YES
                                            attributes:nil
                                                 error:nil];
    return directory;
}

struct MappedSurfaceSlot {
    int fd = -1;
    void* address = nullptr;
    size_t length = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    std::string path;

    void reset() {
        if (address != nullptr && length != 0) munmap(address, length);
        if (fd >= 0) close(fd);
        fd = -1;
        address = nullptr;
        length = 0;
        width = 0;
        height = 0;
        stride = 0;
        path.clear();
    }
};

std::unordered_map<uint64_t, MappedSurfaceSlot>& surfaceSlotMap() {
    static std::unordered_map<uint64_t, MappedSurfaceSlot> mappings;
    return mappings;
}

void releaseSurfaceSlot(uint64_t windowKey) {
    if (windowKey == 0) return;
    auto& mappings = surfaceSlotMap();
    auto iterator = mappings.find(windowKey);
    if (iterator == mappings.end()) return;
    const std::string path = iterator->second.path;
    iterator->second.reset();
    mappings.erase(iterator);
    if (!path.empty()) unlink(path.c_str());
}

bool ensureMappedSurfaceSlot(MappedSurfaceSlot& slot,
                             uint64_t windowKey,
                             uint32_t width,
                             uint32_t height,
                             uint32_t stride) {
    const size_t byteCount = MosaicSurfaceSlotDoubleByteCount(height, stride);
    if (byteCount == 0) return false;
    if (slot.address != nullptr && slot.length == byteCount &&
        slot.width == width && slot.height == height && slot.stride == stride) {
        return true;
    }

    slot.reset();
    NSString* name = [NSString stringWithFormat:@"%@-%llu.bgra",
                      safeFrameKey(), (unsigned long long)windowKey];
    NSString* path = [surfaceSlotDirectory() URLByAppendingPathComponent:name].path;
    const int fd = open(path.fileSystemRepresentation, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) {
        std::fprintf(stderr, "[MosaicQtQPA] surface slot open failed %s\n",
                     path.fileSystemRepresentation);
        std::fflush(stderr);
        return false;
    }
    if (ftruncate(fd, static_cast<off_t>(byteCount)) != 0) {
        close(fd);
        return false;
    }
    void* address = mmap(nullptr, byteCount, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED) {
        close(fd);
        return false;
    }
    slot.fd = fd;
    slot.address = address;
    slot.length = byteCount;
    slot.width = width;
    slot.height = height;
    slot.stride = stride;
    slot.path = path.fileSystemRepresentation != nullptr ? path.fileSystemRepresentation : "";
    auto* header = static_cast<MosaicSurfaceSlotHeader*>(address);
    header->magic = MOSAIC_SURFACE_SLOT_MAGIC;
    header->version = MOSAIC_SURFACE_SLOT_VERSION;
    header->width = width;
    header->height = height;
    header->stride = stride;
    header->generation = 0;
    header->window_key = windowKey;
    std::fprintf(stdout, "__MOSAIC_SURFACE__%s\n", path.fileSystemRepresentation);
    std::fflush(stdout);
    return true;
}

// WindowServer on the host cannot IOSurfaceLookup into the App Extension.
// Adapters write a double-buffered BGRA mmap the host samples on a display link.
void publishSurfaceSlot(const QImage& source, QWindow* window) {
    if (source.isNull() || window == nullptr) return;
    const QImage image = source.format() == QImage::Format_ARGB32_Premultiplied
        ? source : source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) return;

    const uint32_t width = static_cast<uint32_t>(image.width());
    const uint32_t height = static_cast<uint32_t>(image.height());
    const uint32_t stride = width * 4u;
    const uint64_t windowKey = windowIDFor(window);
    if (windowKey == 0) return;
    MappedSurfaceSlot& slot = surfaceSlotMap()[windowKey];
    if (!ensureMappedSurfaceSlot(slot, windowKey, width, height, stride)) return;

    auto* header = static_cast<MosaicSurfaceSlotHeader*>(slot.address);
    const uint32_t nextGeneration = header->generation + 1u;
    const size_t offset = MosaicSurfaceSlotPixelOffsetForGeneration(
        nextGeneration, height, stride, slot.length);
    auto* destination = static_cast<uint8_t*>(slot.address) + offset;
    const size_t rowBytes = stride;
    const size_t sourceStride = static_cast<size_t>(image.bytesPerLine());
    for (int y = 0; y < image.height(); ++y) {
        std::memcpy(destination + static_cast<size_t>(y) * stride,
                    image.constScanLine(y), std::min(rowBytes, sourceStride));
    }
    __atomic_store_n(&header->generation, nextGeneration, __ATOMIC_RELEASE);
}

bool openGLBackendAvailable() {
    using RankFn = int (*)(const MOSAICGraphicsBackendRequirements*, uint32_t*, uint32_t, uint32_t*);
    auto rank = reinterpret_cast<RankFn>(dlsym(RTLD_DEFAULT, "MOSAICGraphicsRankBackendsForProcess"));
    if (rank == nullptr || NSClassFromString(@"NSOpenGLContext") == Nil ||
        NSClassFromString(@"NSOpenGLPixelFormat") == Nil) return false;
    MOSAICGraphicsBackendRequirements requirements{};
    requirements.guestAPI = MOSAICGraphicsAPIOpenGL;
    requirements.presentation = 1;
    requirements.offscreen = 1;
    requirements.sharedContexts = 1;
    requirements.allowTranslation = 1;
    uint32_t count = 0;
    return rank(&requirements, nullptr, 0, &count) != 0 && count != 0;
}

class IOSurfacePublisher final {
public:
    ~IOSurfacePublisher() {
        for (IOSurfaceRef surface : surfaces_) {
            if (surface != nullptr) CFRelease(surface);
        }
    }

    void publish(const QImage& source, QWindow* window) {
        if (source.isNull() || window == nullptr) return;
        QImage image = source.format() == QImage::Format_ARGB32_Premultiplied
            ? source : source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        if (image.isNull()) return;

        const int occupied = occupiedSamples(image);
        if (!loggedOccupancy_ || occupied != lastOccupied_) {
            loggedOccupancy_ = true;
            lastOccupied_ = occupied;
            std::fprintf(stderr,
                "[MosaicQtQPA] backing store occupancy=%d format=%d %dx%d dpr=%.2f\n",
                occupied, static_cast<int>(source.format()),
                image.width(), image.height(), source.devicePixelRatio());
            std::fflush(stderr);
        }

        publishSurfaceSlot(image, window);

        const QRect geometry = window->geometry();
        const int zOrder = windowStackOrder(window);
        const int visible = window->isVisible() ? 1 : 0;
        const uint64_t windowKey = windowIDFor(window);
        if (windowKey == 0) return;
        const bool geometryChanged = lastGeometry_.find(windowKey) == lastGeometry_.end() ||
            lastGeometry_[windowKey] != geometry || lastZ_[windowKey] != zOrder ||
            lastVisible_[windowKey] != visible;
        if (geometryChanged) {
            lastGeometry_[windowKey] = geometry;
            lastZ_[windowKey] = zOrder;
            lastVisible_[windowKey] = visible;
            announceWindowSurfaceID(0, window, image.width(), image.height(), true);
        }
    }

private:
    bool ensure(int width, int height) {
        if (width <= 0 || height <= 0 || width > kMaximumExtent || height > kMaximumExtent) return false;
        if (width_ == width && height_ == height && surfaces_[0] != nullptr && surfaces_[1] != nullptr)
            return true;
        for (IOSurfaceRef& surface : surfaces_) {
            if (surface != nullptr) CFRelease(surface);
            surface = nullptr;
        }
        width_ = width;
        height_ = height;
        const size_t stride = static_cast<size_t>(width) * 4u;
        if (stride == 0 || static_cast<size_t>(height) > SIZE_MAX / stride) return false;
        NSDictionary* properties = @{
            (NSString*)kIOSurfaceWidth: @(width),
            (NSString*)kIOSurfaceHeight: @(height),
            (NSString*)kIOSurfaceBytesPerElement: @4,
            (NSString*)kIOSurfaceBytesPerRow: @(stride),
            (NSString*)kIOSurfaceAllocSize: @(stride * static_cast<size_t>(height)),
            (NSString*)kIOSurfacePixelFormat: @((uint32_t)'BGRA'),
            (NSString*)kIOSurfaceIsGlobal: @YES,
        };
        surfaces_[0] = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
        surfaces_[1] = IOSurfaceCreate((__bridge CFDictionaryRef)properties);
        return surfaces_[0] != nullptr && surfaces_[1] != nullptr;
    }

    static int occupiedSamples(const QImage& image) {
        if (image.isNull() || image.width() <= 0 || image.height() <= 0) return 0;
        const int width = image.width();
        const int height = image.height();
        const int stepY = std::max(1, height / 48);
        const int stepX = std::max(1, width / 48);
        int occupied = 0;
        for (int y = 0; y < height; y += stepY) {
            const auto* row = reinterpret_cast<const uint32_t*>(image.constScanLine(y));
            if (row == nullptr) continue;
            for (int x = 0; x < width; x += stepX) {
                if ((row[x] & 0x00FFFFFFu) != 0u) ++occupied;
            }
        }
        return occupied;
    }

    IOSurfaceRef surfaces_[2] = {nullptr, nullptr};
    size_t next_ = 0;
    int width_ = 0;
    int height_ = 0;
    bool loggedOccupancy_ = false;
    int lastOccupied_ = -1;
    std::unordered_map<uint64_t, QRect> lastGeometry_;
    std::unordered_map<uint64_t, int> lastZ_;
    std::unordered_map<uint64_t, int> lastVisible_;
};

class MosaicScreen final : public QPlatformScreen {
public:
    MosaicScreen()
        : geometry_(0, 0,
                    boundedDimension("MOSAIC_QT_SCREEN_WIDTH", kDefaultWidth),
                    boundedDimension("MOSAIC_QT_SCREEN_HEIGHT", kDefaultHeight)),
          scale_(configuredScale()) {}

    QRect geometry() const override { return geometry_; }
    QRect availableGeometry() const override { return geometry_; }
    int depth() const override { return 32; }
    QImage::Format format() const override { return QImage::Format_ARGB32_Premultiplied; }
    qreal devicePixelRatio() const override { return scale_; }
    qreal refreshRate() const override { return 60.0; }
    QSizeF physicalSize() const override {
        constexpr qreal pointsPerInch = 163.0;
        return QSizeF(geometry_.width() / pointsPerInch * 25.4,
                      geometry_.height() / pointsPerInch * 25.4);
    }
    QString name() const override { return QStringLiteral("Mosaic iPad Display"); }

private:
    QRect geometry_;
    qreal scale_;
};

QRect mosaicBoundedWindowGeometry(QWindow* window, const QRect& requested) {
    int maximumWidth = kMaximumExtent;
    int maximumHeight = kMaximumExtent;
    if (window != nullptr && window->isTopLevel()) {
        const QScreen* screen = window->screen();
        const QRect available = screen != nullptr
            ? screen->availableGeometry() : QRect(0, 0, kDefaultWidth, kDefaultHeight);
        maximumWidth = std::clamp(available.width(), 1, kMaximumExtent);
        maximumHeight = std::clamp(available.height(), 1, kMaximumExtent);
    }
    return QRect(requested.x(), requested.y(),
                 std::clamp(requested.width(), 1, maximumWidth),
                 std::clamp(requested.height(), 1, maximumHeight));
}

class MosaicWindow final : public QPlatformWindow {
public:
    explicit MosaicWindow(QWindow* window)
        : QPlatformWindow(window), geometry_(mosaicBoundedWindowGeometry(window, window->geometry())) {
        if (!geometry_.isValid() || geometry_.isEmpty())
            geometry_ = mosaicBoundedWindowGeometry(window, QRect(0, 0, 800, 600));
        registerWindow(window);
    }

    ~MosaicWindow() override {
        QWindow* w = window();
        const uint64_t windowID = windowIDFor(w);
        announceWindowSurface(nullptr, w, 0, 0, false);
        releaseSurfaceSlot(windowID);
        unregisterWindow(w);
        announceWindowStackMetadata();
    }

    void setGeometry(const QRect& rect) override {
        const QRect bounded = mosaicBoundedWindowGeometry(window(), rect);
        if (rect.size() != bounded.size()) {
            std::fprintf(stderr,
                         "[MosaicQtQPA] clamped top-level geometry %dx%d -> %dx%d screen=%s\n",
                         rect.width(), rect.height(), bounded.width(), bounded.height(),
                         window() != nullptr && window()->screen() != nullptr
                             ? window()->screen()->name().toUtf8().constData() : "unknown");
        }
        if (geometry_ == bounded) return;
        geometry_ = bounded;
        QWindowSystemInterface::handleGeometryChange(window(), geometry_);
        announceWindowSurface(nullptr, window(), 0, 0, true);
        if (visible_) QWindowSystemInterface::handleExposeEvent(window(), QRegion(QRect(QPoint(), geometry_.size())));
    }
    QRect geometry() const override { return geometry_; }
    void setVisible(bool visible) override {
        visible_ = visible;
        QWindow* w = window();
        if (w == nullptr) return;

        // Do not call QPlatformWindow::setVisible: the default implementation
        // posts a full-rect expose and flushWindowSystemEvents(). Flushing
        // during QWindowPrivate::destroy() (FreeCAD SplashScreen teardown)
        // delivers that event against a dying QWindow and SIGSEGVs.
        if (!visible) {
            announceWindowSurface(nullptr, w, 0, 0, true);
            if (QWindowPrivate::get(w)->visibilityOnDestroy) return;
            QWindowSystemInterface::handleExposeEvent(w, QRegion());
            return;
        }

        // Showing a top-level window is also a stacking transition. Popup/menu
        // windows may be created long before they become visible, so creation
        // order alone is not a valid z-order. Keep presentation and input hit
        // testing on the same canonical stack.
        moveWindowToFront(w);
        announceWindowStackMetadata();
        QWindowSystemInterface::handleExposeEvent(w, QRegion(QRect(QPoint(), geometry_.size())));
        // Startup (FreeCAD splash/MainWindow) happens before QApplication::exec().
        // Without a flush the expose sits in the queue, never paints, and the
        // host only ever sees surface=0 metadata.
        QWindowSystemInterface::flushWindowSystemEvents();
        // An expose only tells Qt that pixels are visible; it does not schedule
        // a paint/update cycle. Queue a real QPlatformWindow update so QWidget
        // backing stores paint their first frame even when no input arrives.
        QPlatformWindow::requestUpdate();
        const QSize exposeSize = geometry_.size();
        QTimer::singleShot(0, w, [w, exposeSize] {
            if (w != nullptr && w->isVisible()) {
                QWindowSystemInterface::handleExposeEvent(w, QRegion(QRect(QPoint(), exposeSize)));
                w->requestUpdate();
                if (QGuiApplication::focusWindow() == nullptr && windowAcceptsActivation(w))
                    QWindowSystemInterface::handleFocusWindowChanged(w);
            }
        });
    }
    bool isExposed() const override { return visible_ && !geometry_.isEmpty(); }
    bool isActive() const override { return QGuiApplication::focusWindow() == window(); }
    WId winId() const override { return reinterpret_cast<WId>(this); }
    bool close() override { return QWindowSystemInterface::handleCloseEvent(window()); }
    void requestActivateWindow() override {
        QWindow* w = window();
        if (w == nullptr) return;
        moveWindowToFront(w);
        if (windowAcceptsActivation(w)) QWindowSystemInterface::handleFocusWindowChanged(w);
        announceWindowStackMetadata();
    }
    void raise() override {
        moveWindowToFront(window());
        announceWindowStackMetadata();
    }
    void lower() override {
        moveWindowToBack(window());
        announceWindowStackMetadata();
    }
    bool setKeyboardGrabEnabled(bool grab) override {
        QWindow* w = window();
        if (w == nullptr) return false;
        if (grab) MosaicQtSetKeyboardGrabWindow(w);
        else MosaicQtReleaseKeyboardGrab(w);
        return true;
    }
    bool setMouseGrabEnabled(bool grab) override {
        QWindow* w = window();
        if (w == nullptr) return false;
        if (grab) {
            // A mouse-grabbing popup must also be topmost in Mosaic's canonical
            // stack; otherwise the host can render one order while the guest
            // routes input using another.
            moveWindowToFront(w);
            announceWindowStackMetadata();
            MosaicQtSetMouseGrabWindow(w);
        } else {
            MosaicQtReleaseMouseGrab(w);
        }
        return true;
    }
    void setWindowState(Qt::WindowStates state) override {
        QWindowSystemInterface::handleWindowStateChanged(window(), state);
        announceWindowSurface(nullptr, window(), 0, 0, true);
    }
    QPoint mapToGlobal(const QPoint& pos) const override { return geometry_.topLeft() + pos; }
    QPoint mapFromGlobal(const QPoint& pos) const override { return pos - geometry_.topLeft(); }
    qreal devicePixelRatio() const override {
        return window()->screen() != nullptr ? window()->screen()->devicePixelRatio() : configuredScale();
    }
    void requestUpdate() override {
        if (!visible_ || window() == nullptr) return;
        // QPlatformWindow owns the update-request timer and delivers
        // QEvent::UpdateRequest to the QWindow. Re-emitting expose here leaves
        // QWidget backing stores idle until unrelated input happens.
        QPlatformWindow::requestUpdate();
    }
    void propagateSizeHints() override {}

private:
    QRect geometry_;
    bool visible_ = false;
};

class MosaicBackingStore final : public QPlatformBackingStore {
public:
    explicit MosaicBackingStore(QWindow* window) : QPlatformBackingStore(window) {}

    QPaintDevice* paintDevice() override { return &image_; }
    void resize(const QSize& size, const QRegion&) override {
        // QBackingStore passes the logical QWidget size on Cocoa-style
        // platforms. The platform backing store owns the Retina allocation;
        // QBackingStore then wraps these pixels with the window DPR so QPainter
        // still sees the original logical dimensions.
        const qreal dpr = window() != nullptr ? window()->devicePixelRatio() : configuredScale();
        const QSize bounded(
            std::clamp(static_cast<int>(std::ceil(size.width() * dpr)), 1, kMaximumExtent),
            std::clamp(static_cast<int>(std::ceil(size.height() * dpr)), 1, kMaximumExtent));
        if (image_.size() != bounded) {
            image_ = QImage(bounded, QImage::Format_ARGB32_Premultiplied);
            image_.fill(Qt::black);
            std::fprintf(stderr, "[MosaicQtQPA] backing store resized %dx%d dpr=%.2f (logical %dx%d)\n",
                         bounded.width(), bounded.height(), dpr, size.width(), size.height());
            std::fflush(stderr);
        }
        // Cocoa does the same: the paint device is a Retina QImage whose DPR
        // makes QPainter treat widget coordinates as logical points. Without
        // this, QWidget draws into the top-left quarter of a 2x buffer and the
        // host shows a letterboxed black rectangle.
        image_.setDevicePixelRatio(std::max(1.0, dpr));
    }
    void flush(QWindow* target, const QRegion&, const QPoint&) override {
        publisher_.publish(image_, target != nullptr ? target : window());
    }
    // Keep Qt's non-reentrant GLES compositor. defaultFramebufferObject()
    // resolves the FBO by native-context identity below, so top-level rendering
    // cannot accidentally target a shared QOpenGLWidget context.
#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
    FlushResult rhiFlush(QWindow* target, qreal sourceDevicePixelRatio,
                         const QRegion& region, const QPoint& offset,
                         QPlatformTextureList* textures, bool translucentBackground,
                         qreal sourceTransformFactor) override {
        (void)sourceTransformFactor;
        return composeAndPublish(target, sourceDevicePixelRatio, region, offset,
                                 textures, translucentBackground);
    }
#else
    FlushResult rhiFlush(QWindow* target, qreal sourceDevicePixelRatio,
                         const QRegion& region, const QPoint& offset,
                         QPlatformTextureList* textures, bool translucentBackground) override {
        return composeAndPublish(target, sourceDevicePixelRatio, region, offset,
                                 textures, translucentBackground);
    }
#endif
    QImage toImage() const override { return image_; }

private:
    struct TextureReadback {
        QRhiReadbackResult result;
        QRect geometry;
        QRect clip;
        QPlatformTextureList::Flags flags;
        bool completed = false;
    };

    static QImage imageForReadback(const QRhiReadbackResult& result,
                                   QPlatformTextureList::Flags flags) {
        if (result.pixelSize.isEmpty() || result.data.isEmpty()) return {};
        QImage::Format format = QImage::Format_Invalid;
        switch (result.format) {
            case QRhiTexture::RGBA8:
                format = flags.testFlag(QPlatformTextureList::NeedsPremultipliedAlphaBlending)
                    ? QImage::Format_RGBA8888_Premultiplied
                    : QImage::Format_RGBA8888;
                break;
            case QRhiTexture::BGRA8:
                format = flags.testFlag(QPlatformTextureList::NeedsPremultipliedAlphaBlending)
                    ? QImage::Format_ARGB32_Premultiplied
                    : QImage::Format_ARGB32;
                break;
            default:
                return {};
        }
        const qsizetype rowBytes = static_cast<qsizetype>(result.pixelSize.width()) * 4;
        const qsizetype required = rowBytes * result.pixelSize.height();
        if (rowBytes <= 0 || required <= 0 || result.data.size() < required) return {};
        return QImage(reinterpret_cast<const uchar*>(result.data.constData()),
                      result.pixelSize.width(), result.pixelSize.height(),
                      static_cast<qsizetype>(rowBytes), format).copy();
    }

    static void drawTexture(QPainter& painter,
                            const TextureReadback& readback,
                            QRhi* rhi,
                            qreal targetDevicePixelRatio,
                            const QPoint& offset) {
        QImage texture = imageForReadback(readback.result, readback.flags);
        if (texture.isNull() || readback.geometry.isEmpty() || readback.clip.isEmpty()) return;

        const bool mirror = readback.flags.testFlag(QPlatformTextureList::MirrorVertically);
        if (rhi->isYUpInFramebuffer() != mirror) texture = texture.mirrored(false, true);

        QRect logicalTarget = readback.geometry.translated(-offset);
        const QRect logicalClip = readback.clip.translated(logicalTarget.topLeft());
        logicalTarget = logicalTarget.intersected(logicalClip);
        if (logicalTarget.isEmpty()) return;

        const qreal sourceScaleX =
            static_cast<qreal>(texture.width()) / std::max(1, readback.geometry.width());
        const qreal sourceScaleY =
            static_cast<qreal>(texture.height()) / std::max(1, readback.geometry.height());
        const QRect sourceRect(
            qRound(readback.clip.x() * sourceScaleX),
            qRound(readback.clip.y() * sourceScaleY),
            qRound(readback.clip.width() * sourceScaleX),
            qRound(readback.clip.height() * sourceScaleY));
        const QRect targetRect(
            qRound(logicalTarget.x() * targetDevicePixelRatio),
            qRound(logicalTarget.y() * targetDevicePixelRatio),
            qRound(logicalTarget.width() * targetDevicePixelRatio),
            qRound(logicalTarget.height() * targetDevicePixelRatio));
        painter.drawImage(targetRect, texture, sourceRect);
    }

    FlushResult composeAndPublish(QWindow* target,
                                  qreal sourceDevicePixelRatio,
                                  const QRegion& region,
                                  const QPoint& offset,
                                  QPlatformTextureList* textures,
                                  bool translucentBackground) {
        (void)sourceDevicePixelRatio;
        (void)region;
        QWindow* outputWindow = target != nullptr ? target : window();
        if (outputWindow == nullptr) return FlushFailed;
        if (textures == nullptr || textures->isEmpty()) {
            publisher_.publish(image_, outputWindow);
            return FlushSuccess;
        }

        QRhi* rhi = QPlatformBackingStore::rhi(outputWindow);
        if (rhi == nullptr) return FlushFailed;

        const int textureCount = textures->count();
        std::vector<TextureReadback> readbacks(static_cast<size_t>(textureCount));
        QRhiCommandBuffer* commandBuffer = nullptr;
        if (rhi->beginOffscreenFrame(&commandBuffer) != QRhi::FrameOpSuccess ||
            commandBuffer == nullptr) {
            return FlushFailed;
        }

        QRhiResourceUpdateBatch* updates = rhi->nextResourceUpdateBatch();
        for (int index = 0; index < textureCount; ++index) {
            TextureReadback& readback = readbacks[static_cast<size_t>(index)];
            readback.geometry = textures->geometry(index);
            readback.clip = textures->clipRect(index);
            readback.flags = textures->flags(index);
            if (QRhiTexture* texture = textures->texture(index)) {
                readback.result.completed = [&readback] { readback.completed = true; };
                updates->readBackTexture(QRhiReadbackDescription(texture), &readback.result);
            } else {
                readback.completed = true;
            }
        }
        commandBuffer->resourceUpdate(updates);
        if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) return FlushFailed;

        for (const TextureReadback& readback : readbacks) {
            if (!readback.completed) return FlushFailed;
        }

        QImage composed(image_.size(), QImage::Format_ARGB32_Premultiplied);
        composed.fill(translucentBackground ? Qt::transparent : Qt::black);
        composed.setDevicePixelRatio(1.0);
        QPainter painter(&composed);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        const qreal targetDpr = outputWindow->devicePixelRatio();

        for (const TextureReadback& readback : readbacks) {
            if (!readback.flags.testFlag(QPlatformTextureList::StacksOnTop))
                drawTexture(painter, readback, rhi, targetDpr, offset);
        }
        QImage raster = image_;
        raster.setDevicePixelRatio(1.0);
        painter.drawImage(QPoint(0, 0), raster);
        for (const TextureReadback& readback : readbacks) {
            if (readback.flags.testFlag(QPlatformTextureList::StacksOnTop))
                drawTexture(painter, readback, rhi, targetDpr, offset);
        }
        painter.end();

        publisher_.publish(composed, outputWindow);
        if (!loggedComposite_) {
            loggedComposite_ = true;
            std::fprintf(stderr,
                "[MosaicQtQPA] composed raster with %d render-to-texture widget(s) at %dx%d\n",
                textureCount, composed.width(), composed.height());
            for (int index = 0; index < textureCount; ++index) {
                const TextureReadback& readback = readbacks[static_cast<size_t>(index)];
                std::fprintf(stderr,
                    "[MosaicQtQPA] rtt[%d] geometry=%d,%d %dx%d clip=%dx%d texture=%dx%d flags=%u\n",
                    index, readback.geometry.x(), readback.geometry.y(),
                    readback.geometry.width(), readback.geometry.height(),
                    readback.clip.width(), readback.clip.height(),
                    readback.result.pixelSize.width(), readback.result.pixelSize.height(),
                    static_cast<unsigned>(int(readback.flags)));
            }
            std::fflush(stderr);
        }
        return FlushSuccess;
    }

    QImage image_;
    IOSurfacePublisher publisher_;
    bool loggedComposite_ = false;
};

class MosaicOffscreenSurface final : public QPlatformOffscreenSurface {
public:
    explicit MosaicOffscreenSurface(QOffscreenSurface* surface) : QPlatformOffscreenSurface(surface) {}
    QSurfaceFormat format() const override { return offscreenSurface()->requestedFormat(); }
    bool isValid() const override { return true; }
};

#ifndef QT_NO_OPENGL
class MosaicOpenGLContext final : public QPlatformOpenGLContext {
public:
    explicit MosaicOpenGLContext(QOpenGLContext* context)
        : actual_(context->format()) {
        // The compatibility facade accepts desktop OpenGL requests from CAD
        // guests, but the native context below is always backed by EAGL ES 3.
        // Reporting the desktop request as the actual format makes QRhiGles2
        // select desktop capabilities and shaders, and prevents QOpenGLWidget
        // textures from being wrapped by the top-level compositor.
        actual_.setRenderableType(QSurfaceFormat::OpenGLES);
        actual_.setVersion(3, 0);
        actual_.setProfile(QSurfaceFormat::NoProfile);
        Class pixelFormatClass = NSClassFromString(@"NSOpenGLPixelFormat");
        Class contextClass = NSClassFromString(@"NSOpenGLContext");
        if (pixelFormatClass == Nil || contextClass == Nil) return;

        const uint32_t attributes[] = {
            kPfaDoubleBuffer,
            kPfaAccelerated,
            kPfaColorSize, 32,
            kPfaAlphaSize, 8,
            kPfaDepthSize, 24,
            kPfaStencilSize, 8,
            kPfaOpenGLProfile, kProfile32Core,
            0
        };
        id pixelAlloc = ((id (*)(id, SEL))objc_msgSend)((id)pixelFormatClass, sel_registerName("alloc"));
        pixelFormat_ = ((id (*)(id, SEL, const uint32_t*))objc_msgSend)(
            pixelAlloc, sel_registerName("initWithAttributes:"), attributes);
        if (pixelFormat_ == nil) return;

        id shareNative = nil;
        if (QPlatformOpenGLContext* shareHandle = context->shareHandle()) {
            if (auto* share = dynamic_cast<MosaicOpenGLContext*>(shareHandle)) shareNative = share->nativeContext_;
        }
        id contextAlloc = ((id (*)(id, SEL))objc_msgSend)((id)contextClass, sel_registerName("alloc"));
        nativeContext_ = ((id (*)(id, SEL, id, id))objc_msgSend)(
            contextAlloc, sel_registerName("initWithFormat:shareContext:"), pixelFormat_, shareNative);
        valid_ = nativeContext_ != nil;
    }

    QSurfaceFormat format() const override { return actual_; }
    bool isValid() const override { return valid_; }
    bool isSharing() const override { return valid_ && context() != nullptr && context()->shareContext() != nullptr; }

    bool makeCurrent(QPlatformSurface* surface) override {
        if (!valid_) return false;
        const QSize size = drawablePixelSize(surface);
        if (size.width() > 1 && size.height() > 1) {
            using ResizeFn = void (*)(void*, double, double);
            if (auto resize = reinterpret_cast<ResizeFn>(dlsym(RTLD_DEFAULT, "MosaicOpenGLContextSetDrawableSize")))
                resize((__bridge void*)nativeContext_, size.width(), size.height());
        }
        ((void (*)(id, SEL))objc_msgSend)(nativeContext_, sel_registerName("makeCurrentContext"));
        return currentContext() == nativeContext_;
    }

    void doneCurrent() override {
        Class contextClass = NSClassFromString(@"NSOpenGLContext");
        if (contextClass != Nil)
            ((void (*)(id, SEL))objc_msgSend)((id)contextClass, sel_registerName("clearCurrentContext"));
    }

    void swapBuffers(QPlatformSurface* surface) override {
        if (!valid_) return;
        if (auto* windowSurface = dynamic_cast<MosaicWindow*>(surface)) {
            using CopyFn = uint32_t (*)(void*, uint32_t, uint32_t, uint32_t*, uint32_t*);
            auto copy = reinterpret_cast<CopyFn>(
                dlsym(RTLD_DEFAULT, "MosaicOpenGLContextCopyFrameToIOSurface"));
            if (copy != nullptr) {
                const QSize requested = nativePixelSize(windowSurface);
                uint32_t surfaceWidth = 0;
                uint32_t surfaceHeight = 0;
                const uint32_t surfaceID = copy(
                    (__bridge void*)nativeContext_,
                    static_cast<uint32_t>(std::max(1, requested.width())),
                    static_cast<uint32_t>(std::max(1, requested.height())),
                    &surfaceWidth, &surfaceHeight);
                if (surfaceID != 0 && surfaceWidth != 0 && surfaceHeight != 0) {
                    announceWindowSurfaceID(static_cast<IOSurfaceID>(surfaceID),
                                            windowSurface->window(),
                                            static_cast<int>(surfaceWidth),
                                            static_cast<int>(surfaceHeight), true);
                }
                // The bridge exists, so never fall back to the legacy global
                // PNG publisher on a transient readback miss. A later swap will
                // update this exact QWindow when the drawable becomes ready.
                return;
            }
        }
        ((void (*)(id, SEL))objc_msgSend)(nativeContext_, sel_registerName("flushBuffer"));
    }

    GLuint defaultFramebufferObject(QPlatformSurface*) const override {
        using DefaultFn = unsigned int (*)(void*);
        auto function = reinterpret_cast<DefaultFn>(
            dlsym(RTLD_DEFAULT, "MosaicOpenGLContextDefaultFramebuffer"));
        return function != nullptr ? function((__bridge void*)nativeContext_) : 0;
    }

    QFunctionPointer getProcAddress(const char* name) override {
        if (name == nullptr || name[0] == '\0') return nullptr;
        // These calls carry Mosaic-specific semantics and must not bypass M8:
        // glBindFramebuffer virtualizes desktop FBO 0 onto the EAGL target,
        // while glShaderSource translates shaders emitted by desktop guests.
        // Other entry points still resolve directly to GLES so Qt observes the
        // real ES capabilities instead of M8's guest-facing desktop identity.
        if (std::strcmp(name, "glBindFramebuffer") == 0) {
            if (void* wrapper = dlsym(RTLD_DEFAULT, "MosaicOpenGLBindFramebuffer"))
                return reinterpret_cast<QFunctionPointer>(wrapper);
        }
        if (std::strcmp(name, "glShaderSource") == 0) {
            if (void* wrapper = dlsym(RTLD_DEFAULT, "MosaicOpenGLShaderSource"))
                return reinterpret_cast<QFunctionPointer>(wrapper);
        }
        using ResolveFn = void* (*)(const char*);
        auto resolve = reinterpret_cast<ResolveFn>(dlsym(RTLD_DEFAULT, "MosaicOpenGLESResolve"));
        if (resolve != nullptr) {
            if (void* symbol = resolve(name)) return reinterpret_cast<QFunctionPointer>(symbol);
        }
        return reinterpret_cast<QFunctionPointer>(dlsym(RTLD_DEFAULT, name));
    }

private:
    static QSize nativePixelSize(const MosaicWindow* windowSurface) {
        if (windowSurface == nullptr) return QSize(1, 1);
        return pixelSizeForWindow(windowSurface->window());
    }

    static QSize pixelSizeForWindow(const QWindow* window) {
        if (window == nullptr) return {};
        const qreal dpr = window->devicePixelRatio();
        const QSize logical = window->size();
        if (logical.width() <= 0 || logical.height() <= 0) return {};
        return QSize(
            std::clamp(static_cast<int>(std::ceil(logical.width() * dpr)), 1, kMaximumExtent),
            std::clamp(static_cast<int>(std::ceil(logical.height() * dpr)), 1, kMaximumExtent));
    }

    QSize drawablePixelSize(QPlatformSurface* surface) const {
        if (auto* windowSurface = dynamic_cast<MosaicWindow*>(surface))
            return nativePixelSize(windowSurface);

        // QOpenGLWidget makes current against a QOffscreenSurface. Passing
        // 1x1 here used to shrink the default FBO so Coin/Quarter's
        // glBindFramebuffer(0) discarded the 3D view. Prefer the share
        // window, then any visible top-level, and otherwise leave the
        // existing framebuffer (1400x900 at context creation) alone.
        if (QOpenGLContext* ctx = context()) {
            if (QOpenGLContext* share = ctx->shareContext()) {
                if (QSurface* shareSurface = share->surface()) {
                    if (shareSurface->surfaceClass() == QSurface::Window) {
                        const QSize shared = pixelSizeForWindow(static_cast<QWindow*>(shareSurface));
                        if (!shared.isEmpty()) return shared;
                    }
                }
            }
        }
        if (const QSize focused = pixelSizeForWindow(QGuiApplication::focusWindow()); !focused.isEmpty())
            return focused;
        const auto windows = QGuiApplication::topLevelWindows();
        for (QWindow* window : windows) {
            const QSize candidate = pixelSizeForWindow(window);
            if (!candidate.isEmpty() && candidate.width() > 1 && candidate.height() > 1)
                return candidate;
        }
        return {};
    }

    static id currentContext() {
        Class contextClass = NSClassFromString(@"NSOpenGLContext");
        return contextClass != Nil
            ? ((id (*)(id, SEL))objc_msgSend)((id)contextClass, sel_registerName("currentContext")) : nil;
    }

    QSurfaceFormat actual_;
    __strong id pixelFormat_ = nil;
    __strong id nativeContext_ = nil;
    bool valid_ = false;
};
#endif  // QT_NO_OPENGL

#ifndef QT_NO_CLIPBOARD
class MosaicClipboard final : public QPlatformClipboard {
public:
    QMimeData* mimeData(QClipboard::Mode mode = QClipboard::Clipboard) override {
        return supportsMode(mode) ? data_.get() : nullptr;
    }
    void setMimeData(QMimeData* data, QClipboard::Mode mode = QClipboard::Clipboard) override {
        if (!supportsMode(mode)) {
            delete data;
            return;
        }
        if (data == data_.get()) return;
        data_.reset(data != nullptr ? data : new QMimeData);
        emitChanged(mode);
    }
    bool supportsMode(QClipboard::Mode mode) const override { return mode == QClipboard::Clipboard; }
    bool ownsMode(QClipboard::Mode mode) const override { return supportsMode(mode) && data_ != nullptr; }

private:
    std::unique_ptr<QMimeData> data_ = std::make_unique<QMimeData>();
};
#endif  // QT_NO_CLIPBOARD

class MosaicNativeInterface final : public QPlatformNativeInterface {
public:
    NativeResourceForIntegrationFunction nativeResourceFunctionForIntegration(
        const QByteArray& resource) override {
        if (resource.compare("registertouchwindow", Qt::CaseInsensitive) == 0) {
            // Qt's macOS widget code unconditionally dereferences the platform
            // native interface before checking whether this hook exists. Mosaic
            // receives input through its own transport, so Cocoa touch-window
            // registration is deliberately unsupported; returning nullptr here
            // is the contract Qt itself checks after obtaining a valid interface.
            return nullptr;
        }
        return QPlatformNativeInterface::nativeResourceFunctionForIntegration(resource);
    }
};

class MosaicInputContext final : public QPlatformInputContext {
public:
    bool isValid() const override { return true; }
    void showInputPanel() override {
        if (visible_) return;
        visible_ = true;
        emitInputPanelVisibleChanged();
        notifyHost(true);
    }
    void hideInputPanel() override {
        if (!visible_) return;
        visible_ = false;
        emitInputPanelVisibleChanged();
        notifyHost(false);
    }
    bool isInputPanelVisible() const override { return visible_; }

private:
    static void notifyHost(bool visible) {
        using InputPanelFn = void (*)(int);
        if (auto function = reinterpret_cast<InputPanelFn>(dlsym(RTLD_DEFAULT, "MOSAICQtSetInputPanelVisible")))
            function(visible ? 1 : 0);
    }
    bool visible_ = false;
};

class MosaicServices final : public QPlatformServices {
public:
    bool openUrl(const QUrl& url) override { return send(url, false); }
    bool openDocument(const QUrl& url) override { return send(url, true); }
    QByteArray desktopEnvironment() const override { return QByteArrayLiteral("MOSAIC"); }

private:
    static bool send(const QUrl& url, bool document) {
        const QByteArray encoded = url.toEncoded();
        if (encoded.isEmpty()) return false;
        using OpenFn = int (*)(const char*, int);
        auto function = reinterpret_cast<OpenFn>(dlsym(RTLD_DEFAULT, "MOSAICQtOpenURL"));
        if (function == nullptr) {
            std::fprintf(stderr, "[MosaicQtQPA] host URL service unavailable for %s\n", encoded.constData());
            return false;
        }
        return function(encoded.constData(), document ? 1 : 0) != 0;
    }
};

bool mosaicObjectInherits(const QObject* object, const char* className) {
    if (object == nullptr || className == nullptr) return false;
    for (const QMetaObject* meta = object->metaObject(); meta != nullptr; meta = meta->superClass()) {
        if (std::strcmp(meta->className(), className) == 0) return true;
    }
    return false;
}

QString mosaicPathForFileDialogUrl(const QUrl& url) {
    if (url.isEmpty()) return QStringLiteral("/Files");
    if (url.isLocalFile()) return url.toLocalFile();
    if (url.scheme().isEmpty()) return url.path().isEmpty() ? url.toString() : url.path();
    return url.path();
}

template <typename Function>
Function mosaicResolveQtWidgetSymbol(const char* symbol) {
    return reinterpret_cast<Function>(dlsym(RTLD_DEFAULT, symbol));
}

class MosaicWidgetFileDialogSession final : public QObject {
public:
    explicit MosaicWidgetFileDialogSession(QObject* dialog)
        : QObject(dialog), dialog_(dialog) {
        pollTimer_.setInterval(40);
        pollTimer_.setTimerType(Qt::CoarseTimer);
        connect(&pollTimer_, &QTimer::timeout, this, [this] { pollResponse(); });
    }

    ~MosaicWidgetFileDialogSession() override {
        if (!requestID_.isEmpty()) cancelHostRequest();
    }

    bool start() {
        if (dialog_.isNull()) return false;
        using BeginFn = int (*)(const char*, char*, size_t);
        const auto begin = mosaicResolveQtWidgetSymbol<BeginFn>("MOSAICQtBeginFileDialog");
        if (begin == nullptr) return false;

        QJsonObject request = buildRequest();
        const QByteArray payload = QJsonDocument(request).toJson(QJsonDocument::Compact);
        char requestID[64] = {};
        if (!begin(payload.constData(), requestID, sizeof(requestID))) return false;
        requestID_ = QByteArray(requestID);
        dialog_->setProperty("_mosaic_file_dialog_bridge_active", true);
        pollTimer_.start();
        std::fprintf(stderr, "[MosaicQtQPA] bridged widget QFileDialog class=%s request=%s mode=%s\n",
                     dialog_->metaObject()->className(), requestID_.constData(),
                     request.value(QStringLiteral("mode")).toString().toUtf8().constData());

        QPointer<QObject> guardedDialog = dialog_;
        QTimer::singleShot(0, dialog_.data(), [guardedDialog] {
            if (!guardedDialog.isNull())
                QMetaObject::invokeMethod(guardedDialog.data(), "hide", Qt::DirectConnection);
        });
        return true;
    }

private:
    QJsonObject buildRequest() const {
        QJsonObject request;
        const int acceptMode = dialog_->property("acceptMode").toInt();
        const int fileMode = dialog_->property("fileMode").toInt();
        QString mode = QStringLiteral("open-file");
        if (acceptMode == 1) mode = QStringLiteral("save-file");
        else if (fileMode == 3) mode = QStringLiteral("open-files");
        else if (fileMode == 2) mode = QStringLiteral("directory");
        request.insert(QStringLiteral("mode"), mode);
        request.insert(QStringLiteral("title"), dialog_->property("windowTitle").toString());

        using DirectoryFn = QUrl (*)(const void*);
        QUrl directory;
        if (const auto function = mosaicResolveQtWidgetSymbol<DirectoryFn>(
                "_ZNK11QFileDialog12directoryUrlEv")) {
            directory = function(dialog_.data());
        }
        request.insert(QStringLiteral("directory"), mosaicPathForFileDialogUrl(directory));

        using StringListFn = QStringList (*)(const void*);
        QString suggestedName;
        if (const auto selectedFiles = mosaicResolveQtWidgetSymbol<StringListFn>(
                "_ZNK11QFileDialog13selectedFilesEv")) {
            const QStringList files = selectedFiles(dialog_.data());
            if (!files.isEmpty()) suggestedName = QFileInfo(files.first()).fileName();
        }
        request.insert(QStringLiteral("suggestedName"), suggestedName);

        QJsonArray nameFilters;
        if (const auto filters = mosaicResolveQtWidgetSymbol<StringListFn>(
                "_ZNK11QFileDialog11nameFiltersEv")) {
            for (const QString& filter : filters(dialog_.data())) nameFilters.append(filter);
        }
        request.insert(QStringLiteral("nameFilters"), nameFilters);

        QJsonArray mimeFilters;
        if (const auto filters = mosaicResolveQtWidgetSymbol<StringListFn>(
                "_ZNK11QFileDialog15mimeTypeFiltersEv")) {
            for (const QString& filter : filters(dialog_.data())) mimeFilters.append(filter);
        }
        request.insert(QStringLiteral("mimeFilters"), mimeFilters);
        request.insert(QStringLiteral("defaultSuffix"), dialog_->property("defaultSuffix").toString());
        request.insert(QStringLiteral("readOnly"),
                       (dialog_->property("options").toInt() & 0x10) != 0);
        return request;
    }

    void pollResponse() {
        if (dialog_.isNull()) {
            requestID_.clear();
            pollTimer_.stop();
            deleteLater();
            return;
        }
        using PollFn = int (*)(const char*, char*, size_t);
        const auto poll = mosaicResolveQtWidgetSymbol<PollFn>("MOSAICQtPollFileDialog");
        if (poll == nullptr) return finish(false, {});
        QByteArray response(128 * 1024, Qt::Uninitialized);
        const int status = poll(requestID_.constData(), response.data(), static_cast<size_t>(response.size()));
        if (status == 0) return;
        if (status < 0) return finish(false, {});
        response.truncate(static_cast<int>(strnlen(response.constData(), static_cast<size_t>(response.size()))));
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(response, &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) return finish(false, {});
        const QJsonObject object = document.object();
        if (!object.value(QStringLiteral("accepted")).toBool(false)) return finish(false, {});
        QStringList paths;
        for (const QJsonValue& value : object.value(QStringLiteral("paths")).toArray()) {
            QString path = value.toString();
            if (!path.startsWith(u'/')) continue;
            if (dialog_->property("acceptMode").toInt() == 1 && QFileInfo(path).suffix().isEmpty()) {
                const QString suffix = dialog_->property("defaultSuffix").toString();
                if (!suffix.isEmpty()) path += u'.' + suffix;
            }
            paths.append(path);
        }
        finish(!paths.isEmpty(), paths);
    }

    void finish(bool accepted, const QStringList& paths) {
        if (dialog_.isNull()) return;
        pollTimer_.stop();
        requestID_.clear();
        QObject* dialog = dialog_.data();
        dialog->setProperty("_mosaic_file_dialog_bridge_active", false);
        if (accepted) {
            using SelectFileFn = void (*)(void*, const QString&);
            const auto selectFile = mosaicResolveQtWidgetSymbol<SelectFileFn>(
                "_ZN11QFileDialog10selectFileERK7QString");
            if (selectFile == nullptr) return rejectDialog();
            for (const QString& path : paths) selectFile(dialog, path);
            std::fprintf(stderr, "[MosaicQtQPA] widget QFileDialog accepted count=%lld\n",
                         static_cast<long long>(paths.size()));
            QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
        } else {
            rejectDialog();
        }
        deleteLater();
    }

    void rejectDialog() {
        if (dialog_.isNull()) return;
        dialog_->setProperty("_mosaic_file_dialog_bridge_active", false);
        std::fprintf(stderr, "[MosaicQtQPA] widget QFileDialog rejected\n");
        QMetaObject::invokeMethod(dialog_.data(), "reject", Qt::QueuedConnection);
    }

    void cancelHostRequest() {
        using CancelFn = void (*)(const char*);
        if (const auto cancel = mosaicResolveQtWidgetSymbol<CancelFn>("MOSAICQtCancelFileDialog"))
            cancel(requestID_.constData());
        requestID_.clear();
    }

    QPointer<QObject> dialog_;
    QByteArray requestID_;
    QTimer pollTimer_;
};

class MosaicWidgetFileDialogFilter final : public QObject {
public:
    explicit MosaicWidgetFileDialogFilter(QObject* parent) : QObject(parent) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == nullptr || event == nullptr || event->type() != QEvent::Show) return false;
        if (!mosaicObjectInherits(watched, "QFileDialog")) return false;
        if (watched->property("_mosaic_file_dialog_bridge_active").toBool()) return false;
        auto* session = new MosaicWidgetFileDialogSession(watched);
        if (!session->start()) {
            session->deleteLater();
            std::fprintf(stderr, "[MosaicQtQPA] widget QFileDialog bridge unavailable class=%s\n",
                         watched->metaObject()->className());
        }
        return false;
    }
};


class MosaicFileDialogHelper final : public QPlatformFileDialogHelper {
    Q_OBJECT
public:
    MosaicFileDialogHelper() {
        pollTimer_.setInterval(40);
        pollTimer_.setTimerType(Qt::CoarseTimer);
        connect(&pollTimer_, &QTimer::timeout, this, &MosaicFileDialogHelper::pollResponse);
    }

    QVariant styleHint(StyleHint hint) const override {
        if (hint == DialogIsQtWindow) return false;
        return QPlatformFileDialogHelper::styleHint(hint);
    }

    void exec() override {
        if (!visible_ && !show(Qt::Dialog, Qt::ApplicationModal, nullptr)) {
            emit reject();
            return;
        }
        QEventLoop loop;
        const auto accepted = connect(this, &QPlatformDialogHelper::accept, &loop, &QEventLoop::quit);
        const auto rejected = connect(this, &QPlatformDialogHelper::reject, &loop, &QEventLoop::quit);
        loop.exec(QEventLoop::DialogExec);
        disconnect(accepted);
        disconnect(rejected);
    }

    bool show(Qt::WindowFlags, Qt::WindowModality, QWindow*) override {
        if (visible_) return true;
        using BeginFn = int (*)(const char*, char*, size_t);
        auto begin = reinterpret_cast<BeginFn>(dlsym(RTLD_DEFAULT, "MOSAICQtBeginFileDialog"));
        if (begin == nullptr) return false;

        const auto opts = options();
        QJsonObject request;
        request.insert(QStringLiteral("mode"), modeName(opts));
        request.insert(QStringLiteral("title"), opts ? opts->windowTitle() : QString());
        QUrl initialDirectory = directory_;
        if (initialDirectory.isEmpty() && opts) initialDirectory = opts->initialDirectory();
        request.insert(QStringLiteral("directory"), pathForUrl(initialDirectory));

        QString suggestedName;
        QList<QUrl> initialFiles = selectedFiles_;
        if (initialFiles.isEmpty() && opts) initialFiles = opts->initiallySelectedFiles();
        if (!initialFiles.isEmpty()) suggestedName = QFileInfo(pathForUrl(initialFiles.first())).fileName();
        request.insert(QStringLiteral("suggestedName"), suggestedName);

        QJsonArray nameFilters;
        if (opts) {
            for (const QString& filter : opts->nameFilters()) nameFilters.append(filter);
            request.insert(QStringLiteral("defaultSuffix"), opts->defaultSuffix());
            request.insert(QStringLiteral("readOnly"), opts->testOption(QFileDialogOptions::ReadOnly));
        }
        request.insert(QStringLiteral("nameFilters"), nameFilters);
        request.insert(QStringLiteral("selectedNameFilter"), selectedNameFilter_);

        QJsonArray mimeFilters;
        if (opts) for (const QString& filter : opts->mimeTypeFilters()) mimeFilters.append(filter);
        request.insert(QStringLiteral("mimeFilters"), mimeFilters);

        const QByteArray payload = QJsonDocument(request).toJson(QJsonDocument::Compact);
        char requestID[64] = {};
        if (!begin(payload.constData(), requestID, sizeof(requestID))) return false;
        requestID_ = QByteArray(requestID);
        visible_ = true;
        pollTimer_.start();
        return true;
    }

    void hide() override {
        if (!visible_) return;
        using CancelFn = void (*)(const char*);
        if (auto cancel = reinterpret_cast<CancelFn>(dlsym(RTLD_DEFAULT, "MOSAICQtCancelFileDialog")))
            cancel(requestID_.constData());
        finish(false, {});
    }

    bool defaultNameFilterDisables() const override { return false; }

    void setDirectory(const QUrl& directory) override { directory_ = directory; }
    QUrl directory() const override { return directory_; }

    void selectFile(const QUrl& filename) override {
        if (filename.isEmpty()) return;
        selectedFiles_ = {filename};
    }
    QList<QUrl> selectedFiles() const override { return selectedFiles_; }

    void setFilter() override {
        if (selectedNameFilter_.isEmpty() && options())
            selectedNameFilter_ = options()->initiallySelectedNameFilter();
    }
    void selectNameFilter(const QString& filter) override { selectedNameFilter_ = filter; }
    QString selectedNameFilter() const override { return selectedNameFilter_; }
    void selectMimeTypeFilter(const QString& filter) override { selectedMimeTypeFilter_ = filter; }
    QString selectedMimeTypeFilter() const override { return selectedMimeTypeFilter_; }

    bool isSupportedUrl(const QUrl& url) const override {
        return url.isEmpty() || url.isLocalFile() || url.scheme().isEmpty() || url.scheme() == QStringLiteral("file");
    }

private:
    static QString pathForUrl(const QUrl& url) {
        if (url.isEmpty()) return QStringLiteral("/Files");
        if (url.isLocalFile()) return url.toLocalFile();
        if (url.scheme().isEmpty()) return url.path().isEmpty() ? url.toString() : url.path();
        return url.path();
    }

    static QString modeName(const QSharedPointer<QFileDialogOptions>& opts) {
        if (!opts) return QStringLiteral("open-file");
        if (opts->acceptMode() == QFileDialogOptions::AcceptSave) return QStringLiteral("save-file");
        switch (opts->fileMode()) {
            case QFileDialogOptions::ExistingFiles: return QStringLiteral("open-files");
            case QFileDialogOptions::Directory:
            case QFileDialogOptions::DirectoryOnly: return QStringLiteral("directory");
            default: return QStringLiteral("open-file");
        }
    }

    void pollResponse() {
        if (!visible_ || requestID_.isEmpty()) return;
        using PollFn = int (*)(const char*, char*, size_t);
        auto poll = reinterpret_cast<PollFn>(dlsym(RTLD_DEFAULT, "MOSAICQtPollFileDialog"));
        if (poll == nullptr) {
            finish(false, {});
            return;
        }
        QByteArray response(128 * 1024, Qt::Uninitialized);
        const int status = poll(requestID_.constData(), response.data(), static_cast<size_t>(response.size()));
        if (status == 0) return;
        if (status < 0) {
            finish(false, {});
            return;
        }
        response.truncate(static_cast<int>(strnlen(response.constData(), static_cast<size_t>(response.size()))));
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(response, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            finish(false, {});
            return;
        }
        const QJsonObject object = document.object();
        if (!object.value(QStringLiteral("accepted")).toBool(false)) {
            finish(false, {});
            return;
        }
        QList<QUrl> files;
        for (const QJsonValue& value : object.value(QStringLiteral("paths")).toArray()) {
            QString path = value.toString();
            if (path.isEmpty() || !path.startsWith(u'/')) continue;
            if (options() && options()->acceptMode() == QFileDialogOptions::AcceptSave &&
                QFileInfo(path).suffix().isEmpty() && !options()->defaultSuffix().isEmpty()) {
                path += u'.' + options()->defaultSuffix();
            }
            files.append(QUrl::fromLocalFile(path));
        }
        finish(!files.isEmpty(), files);
    }

    void finish(bool accepted, const QList<QUrl>& files) {
        if (!visible_ && !accepted) return;
        pollTimer_.stop();
        visible_ = false;
        requestID_.clear();
        if (!accepted) {
            emit reject();
            return;
        }
        selectedFiles_ = files;
        if (!files.isEmpty()) {
            directory_ = QUrl::fromLocalFile(QFileInfo(files.first().toLocalFile()).absolutePath());
            emit fileSelected(files.first());
            emit filesSelected(files);
        }
        emit accept();
    }

    QUrl directory_;
    QList<QUrl> selectedFiles_;
    QString selectedNameFilter_;
    QString selectedMimeTypeFilter_;
    QByteArray requestID_;
    QTimer pollTimer_;
    bool visible_ = false;
};

class MosaicTheme final : public QPlatformTheme {
public:
    MosaicTheme() {
        const bool dark = [] {
            const char* raw = std::getenv("MOSAIC_QT_DARK_MODE");
            return raw != nullptr && (std::strcmp(raw, "1") == 0 || strcasecmp(raw, "true") == 0);
        }();
        if (dark) {
            palette_.setColor(QPalette::Window, QColor(30, 30, 32));
            palette_.setColor(QPalette::WindowText, QColor(245, 245, 247));
            palette_.setColor(QPalette::Base, QColor(22, 22, 24));
            palette_.setColor(QPalette::AlternateBase, QColor(38, 38, 41));
            palette_.setColor(QPalette::Text, QColor(245, 245, 247));
            palette_.setColor(QPalette::Button, QColor(48, 48, 52));
            palette_.setColor(QPalette::ButtonText, QColor(245, 245, 247));
            palette_.setColor(QPalette::Highlight, QColor(10, 132, 255));
            palette_.setColor(QPalette::HighlightedText, Qt::white);
        } else {
            palette_.setColor(QPalette::Window, QColor(246, 246, 248));
            palette_.setColor(QPalette::WindowText, QColor(28, 28, 30));
            palette_.setColor(QPalette::Base, Qt::white);
            palette_.setColor(QPalette::AlternateBase, QColor(242, 242, 247));
            palette_.setColor(QPalette::Text, QColor(28, 28, 30));
            palette_.setColor(QPalette::Button, QColor(235, 235, 240));
            palette_.setColor(QPalette::ButtonText, QColor(28, 28, 30));
            palette_.setColor(QPalette::Highlight, QColor(0, 122, 255));
            palette_.setColor(QPalette::HighlightedText, Qt::white);
        }
        systemFont_ = QFont(QStringLiteral("Helvetica Neue"), 13);
        fixedFont_ = QFont(QStringLiteral("Menlo"), 12);
    }

    Qt::ColorScheme colorScheme() const override {
        return palette_.color(QPalette::Window).lightness() < 128
            ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light;
    }
    const QPalette* palette(Palette = SystemPalette) const override { return &palette_; }
    const QFont* font(Font type = SystemFont) const override {
        return type == FixedFont ? &fixedFont_ : &systemFont_;
    }
    QVariant themeHint(ThemeHint hint) const override {
        if (hint == StyleNames)
            return QStringList{QStringLiteral("Fusion")};
        return QPlatformTheme::themeHint(hint);
    }
    bool usePlatformNativeDialog(DialogType type) const override {
        return type == FileDialog || QPlatformTheme::usePlatformNativeDialog(type);
    }
    QPlatformDialogHelper* createPlatformDialogHelper(DialogType type) const override {
        if (type == FileDialog) return new MosaicFileDialogHelper;
        return QPlatformTheme::createPlatformDialogHelper(type);
    }

private:
    QPalette palette_;
    QFont systemFont_;
    QFont fixedFont_;
};

// QCoreTextFontDatabaseEngineFactory<T> is exported only for Qt's own
// anonymous-namespace QCoreTextFontEngine. Instantiating it here produces an
// unresolved fontEngine() and qcocoa/mosaic fails to dlopen. Use the exported
// QCoreTextFontEngine type from the private header instead.
class MosaicFontDatabase final : public QCoreTextFontDatabase {
public:
    QFontEngine* fontEngine(const QFontDef& fontDef, void* handle) override {
        if (handle == nullptr) return nullptr;
        const auto descriptor = static_cast<CTFontDescriptorRef>(handle);
        const CGFloat size = fontDef.pixelSize > 0.0 ? static_cast<CGFloat>(fontDef.pixelSize)
                                                     : static_cast<CGFloat>(fontDef.pointSize);
        QCFType<CTFontRef> ctFont(CTFontCreateWithFontDescriptor(descriptor, size, nullptr));
        if (ctFont == nullptr) return nullptr;
        return new QCoreTextFontEngine(ctFont, fontDef);
    }

    QFontEngine* fontEngine(const QByteArray& fontData,
                            qreal pixelSize,
                            QFont::HintingPreference hintingPreference) override {
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
        return QCoreTextFontEngine::create(fontData, pixelSize, hintingPreference, {});
#else
        return QCoreTextFontEngine::create(fontData, pixelSize, hintingPreference);
#endif
    }
};

class MosaicIntegration final : public QPlatformIntegration {
public:
    MosaicIntegration()
        : fontDatabase_(std::make_unique<MosaicFontDatabase>()),
#ifndef QT_NO_CLIPBOARD
          clipboard_(std::make_unique<MosaicClipboard>()),
#endif
          nativeInterface_(std::make_unique<MosaicNativeInterface>()),
          inputContext_(std::make_unique<MosaicInputContext>()),
          inputPump_(std::make_unique<MosaicQtInputPump>()) {}

    ~MosaicIntegration() override {
        inputPump_->stop();
        if (screen_ != nullptr) {
            QWindowSystemInterface::handleScreenRemoved(screen_);
            screen_ = nullptr;
        }
    }

    void initialize() override {
        if (screen_ == nullptr) {
            screen_ = new MosaicScreen;
            QWindowSystemInterface::handleScreenAdded(screen_, true);
        }
        QWindowSystemInterface::handleApplicationStateChanged(Qt::ApplicationActive, true);
        if (qGuiApp != nullptr &&
            !qGuiApp->property("_mosaic_widget_file_dialog_filter_installed").toBool()) {
            qGuiApp->installEventFilter(new MosaicWidgetFileDialogFilter(qGuiApp));
            qGuiApp->setProperty("_mosaic_widget_file_dialog_filter_installed", true);
            std::fprintf(stderr, "[MosaicQtQPA] widget QFileDialog fallback bridge installed\n");
        }
        // Keep Fusion as the safe default, but never overwrite a style selected
        // by the launcher. This lets the compatibility layer validate QMacStyle
        // progressively instead of making the QPA silently ignore user/test policy.
        if (qEnvironmentVariableIsEmpty("QT_STYLE_OVERRIDE"))
            qputenv("QT_STYLE_OVERRIDE", "Fusion");
        if (qEnvironmentVariableIsEmpty("QT_WIDGETS_RHI"))
            qputenv("QT_WIDGETS_RHI", "0");
        if (QGuiApplication* app = qGuiApp) {
            const QByteArray style = qgetenv("QT_STYLE_OVERRIDE");
            if (!style.isEmpty()) app->setProperty("_q_styleOverride", QString::fromUtf8(style));
        }
        std::fprintf(stderr, "[MosaicQtQPA] Qt %s family=%s initialized without qcocoa\n",
                     qVersion(), MOSAIC_QT_QPA_FAMILY);
        inputPump_->start();
    }

    bool hasCapability(Capability capability) const override {
        switch (capability) {
            case OpenGL:
            case RasterGLSurface:
            case ThreadedOpenGL:
                return openGLBackendAvailable();
            case ThreadedPixmaps:
            case MultipleWindows:
            case ApplicationState:
                return true;
            case WindowManagement:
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
#ifndef QT_NO_OPENGL
    QPlatformOpenGLContext* createPlatformOpenGLContext(QOpenGLContext* context) const override {
        if (!openGLBackendAvailable()) return nullptr;
        auto* platformContext = new MosaicOpenGLContext(context);
        if (!platformContext->isValid()) {
            delete platformContext;
            return nullptr;
        }
        return platformContext;
    }
#endif
    QAbstractEventDispatcher* createEventDispatcher() const override {
        return new QEventDispatcherCoreFoundation;
    }
    QPlatformFontDatabase* fontDatabase() const override { return fontDatabase_.get(); }
#ifndef QT_NO_CLIPBOARD
    QPlatformClipboard* clipboard() const override { return clipboard_.get(); }
#endif
    QPlatformNativeInterface* nativeInterface() const override { return nativeInterface_.get(); }
    QPlatformInputContext* inputContext() const override { return inputContext_.get(); }
    QPlatformServices* services() const override {
        if (!services_) services_ = std::make_unique<MosaicServices>();
        return services_.get();
    }
    QStringList themeNames() const override { return {QStringLiteral("mosaic")}; }
    QPlatformTheme* createPlatformTheme(const QString& name) const override {
        return name.compare(QStringLiteral("mosaic"), Qt::CaseInsensitive) == 0
            ? new MosaicTheme : QPlatformIntegration::createPlatformTheme(name);
    }
    QVariant styleHint(StyleHint hint) const override {
        switch (hint) {
            case StartDragTime: return 300;
            case PasswordMaskDelay: return 1200;
            case ShowIsMaximized: return false;
            case SetFocusOnTouchRelease: return true;
            default: return QPlatformIntegration::styleHint(hint);
        }
    }

private:
    MosaicScreen* screen_ = nullptr;
    std::unique_ptr<QPlatformFontDatabase> fontDatabase_;
#ifndef QT_NO_CLIPBOARD
    std::unique_ptr<MosaicClipboard> clipboard_;
#endif
    std::unique_ptr<MosaicNativeInterface> nativeInterface_;
    std::unique_ptr<MosaicInputContext> inputContext_;
    std::unique_ptr<MosaicQtInputPump> inputPump_;
    mutable std::unique_ptr<MosaicServices> services_;
};

class MosaicIntegrationPlugin final : public QPlatformIntegrationPlugin {
    Q_OBJECT
    Q_PLUGIN_METADATA(IID QPlatformIntegrationFactoryInterface_iid FILE "metadata.json")
public:
    QPlatformIntegration* create(const QString& system, const QStringList&) override {
        if (system.compare(QStringLiteral("mosaic"), Qt::CaseInsensitive) == 0 ||
            system.compare(QStringLiteral("cocoa"), Qt::CaseInsensitive) == 0) {
            // Must land before QApplication chooses a widget style, but preserve
            // an explicit launcher/user override (for example macOS during native-style validation).
            if (qEnvironmentVariableIsEmpty("QT_STYLE_OVERRIDE"))
                qputenv("QT_STYLE_OVERRIDE", "Fusion");
            if (qEnvironmentVariableIsEmpty("QT_WIDGETS_RHI"))
                qputenv("QT_WIDGETS_RHI", "0");
            return new MosaicIntegration;
        }
        return nullptr;
    }
};

}  // namespace

QWindow* MosaicQtTopStackWindow() {
    return topStackWindow();
}

QWindow* MosaicQtStackWindowAt(const QPointF& globalPosition) {
    return stackWindowAt(globalPosition);
}

QT_END_NAMESPACE

#include "MosaicQtQPA.moc"