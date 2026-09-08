/*
 * Mosaic — Qt QPA native input pump.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Reuses Mosaic's generation-bound SPSC input transport and translates its
 * normalized records directly to QWindowSystemInterface. Pointer records are
 * screen-space so real QPA multi-window presentation can hit-test and capture
 * the correct top-level window without NSEvent/qcocoa.
 *
 * The runner executes FreeCAD inside DispatchQueue.main.sync, so GCD's main
 * queue cannot drain for the lifetime of QApplication::exec(). Wakeups and
 * retries therefore use the Qt thread's CFRunLoop, not dispatch_get_main_queue.
 */
#import <Foundation/Foundation.h>

#include "MosaicQtInputPump.h"

#include <mosaic/core/InputRing.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QPointer>
#include <QtGui/QGuiApplication>
#include <QtGui/QWindow>
#include <qpa/qwindowsysteminterface.h>

#include <CoreFoundation/CoreFoundation.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <fcntl.h>
#include <notify.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

constexpr size_t kMaximumTextSidecarBytes = 1024u * 1024u;
constexpr const char* kWakePrefix = "dev.mosaic.fastinput.";

bool safeToken(NSString* value) {
    if (value.length == 0 || value.length > MOSAIC_INPUT_RING_CHARACTER_BYTES) return false;
    static NSCharacterSet* allowed;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        allowed = [NSCharacterSet characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    });
    return [value rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound;
}

Qt::KeyboardModifiers qtModifiers(uint32_t flags) {
    Qt::KeyboardModifiers result = Qt::NoModifier;
    if ((flags & (1u << 17u)) != 0u) result |= Qt::ShiftModifier;
    if ((flags & (1u << 18u)) != 0u) result |= Qt::ControlModifier;
    if ((flags & (1u << 19u)) != 0u) result |= Qt::AltModifier;
    if ((flags & (1u << 20u)) != 0u) result |= Qt::MetaModifier;
    if ((flags & (1u << 21u)) != 0u) result |= Qt::KeypadModifier;
    return result;
}

Qt::MouseButton qtButton(int32_t button) {
    switch (button) {
        case 0: return Qt::LeftButton;
        case 1: return Qt::RightButton;
        case 2: return Qt::MiddleButton;
        case 3: return Qt::BackButton;
        case 4: return Qt::ForwardButton;
        default: return Qt::NoButton;
    }
}

Qt::MouseButtons qtButtons(uint32_t buttons) {
    Qt::MouseButtons result = Qt::NoButton;
    if ((buttons & (1u << 0u)) != 0u) result |= Qt::LeftButton;
    if ((buttons & (1u << 1u)) != 0u) result |= Qt::RightButton;
    if ((buttons & (1u << 2u)) != 0u) result |= Qt::MiddleButton;
    if ((buttons & (1u << 3u)) != 0u) result |= Qt::BackButton;
    if ((buttons & (1u << 4u)) != 0u) result |= Qt::ForwardButton;
    return result;
}

int qtKeyForMacVirtualKey(uint32_t code, const QString& text) {
    switch (code) {
        case 0: return Qt::Key_A; case 11: return Qt::Key_B; case 8: return Qt::Key_C;
        case 2: return Qt::Key_D; case 14: return Qt::Key_E; case 3: return Qt::Key_F;
        case 5: return Qt::Key_G; case 4: return Qt::Key_H; case 34: return Qt::Key_I;
        case 38: return Qt::Key_J; case 40: return Qt::Key_K; case 37: return Qt::Key_L;
        case 46: return Qt::Key_M; case 45: return Qt::Key_N; case 31: return Qt::Key_O;
        case 35: return Qt::Key_P; case 12: return Qt::Key_Q; case 15: return Qt::Key_R;
        case 1: return Qt::Key_S; case 17: return Qt::Key_T; case 32: return Qt::Key_U;
        case 9: return Qt::Key_V; case 13: return Qt::Key_W; case 7: return Qt::Key_X;
        case 16: return Qt::Key_Y; case 6: return Qt::Key_Z;
        case 18: return Qt::Key_1; case 19: return Qt::Key_2; case 20: return Qt::Key_3;
        case 21: return Qt::Key_4; case 23: return Qt::Key_5; case 22: return Qt::Key_6;
        case 26: return Qt::Key_7; case 28: return Qt::Key_8; case 25: return Qt::Key_9;
        case 29: return Qt::Key_0;
        case 36: return Qt::Key_Return; case 53: return Qt::Key_Escape;
        case 51: return Qt::Key_Backspace; case 48: return Qt::Key_Tab;
        case 49: return Qt::Key_Space;
        case 27: return Qt::Key_Minus; case 24: return Qt::Key_Equal;
        case 33: return Qt::Key_BracketLeft; case 30: return Qt::Key_BracketRight;
        case 42: return Qt::Key_Backslash; case 41: return Qt::Key_Semicolon;
        case 39: return Qt::Key_Apostrophe; case 50: return Qt::Key_QuoteLeft;
        case 43: return Qt::Key_Comma; case 47: return Qt::Key_Period;
        case 44: return Qt::Key_Slash;
        case 123: return Qt::Key_Left; case 124: return Qt::Key_Right;
        case 125: return Qt::Key_Down; case 126: return Qt::Key_Up;
        case 115: return Qt::Key_Home; case 119: return Qt::Key_End;
        case 116: return Qt::Key_PageUp; case 121: return Qt::Key_PageDown;
        case 117: return Qt::Key_Delete;
        case 122: return Qt::Key_F1; case 120: return Qt::Key_F2;
        case 99: return Qt::Key_F3; case 118: return Qt::Key_F4;
        case 96: return Qt::Key_F5; case 97: return Qt::Key_F6;
        case 98: return Qt::Key_F7; case 100: return Qt::Key_F8;
        case 101: return Qt::Key_F9; case 109: return Qt::Key_F10;
        case 103: return Qt::Key_F11; case 111: return Qt::Key_F12;
        default: break;
    }
    if (text.size() == 1) {
        const QChar upper = text.front().toUpper();
        const ushort value = upper.unicode();
        if ((value >= 'A' && value <= 'Z') || (value >= '0' && value <= '9')) return value;
    }
    return Qt::Key_unknown;
}

QWindow* inputWindow() {
    if (QWindow* focus = QGuiApplication::focusWindow()) {
        if (focus->isVisible() &&
            !focus->flags().testFlag(Qt::WindowTransparentForInput)) return focus;
    }
    return MosaicQtTopStackWindow();
}

QWindow* pointerWindowAt(const QPointF& global) {
    // Pointer routing follows the QPA-owned stack, not focusWindow() and not the
    // storage order returned by QGuiApplication::topLevelWindows(). A modal
    // dialog is commonly layered over its still-focused parent; returning the
    // parent first makes Qt's modality filter consume every click and the app
    // appears frozen even though its event loop is healthy.
    return MosaicQtStackWindowAt(global);
}

}  // namespace

namespace {
QPointer<QWindow> gKeyboardGrabWindow;
QPointer<QWindow> gMouseGrabWindow;
}

void MosaicQtSetKeyboardGrabWindow(QWindow* window) {
    gKeyboardGrabWindow = window;
}

void MosaicQtSetMouseGrabWindow(QWindow* window) {
    gMouseGrabWindow = window;
}

void MosaicQtReleaseKeyboardGrab(QWindow* window) {
    if (gKeyboardGrabWindow == window) gKeyboardGrabWindow.clear();
}

void MosaicQtReleaseMouseGrab(QWindow* window) {
    if (gMouseGrabWindow == window) gMouseGrabWindow.clear();
}

void MosaicQtReleaseWindowGrabs(QWindow* window) {
    MosaicQtReleaseKeyboardGrab(window);
    MosaicQtReleaseMouseGrab(window);
}

struct MosaicQtInputPump::Impl : std::enable_shared_from_this<Impl> {
    MosaicInputRing* ring = nullptr;
    size_t ringLength = 0;
    int notifyToken = -1;
    CFRunLoopRef qtLoop = nullptr;
    CFRunLoopTimerRef timer = nullptr;
    dispatch_queue_t notifyQueue = nullptr;
    std::shared_ptr<std::atomic_bool> alive = std::make_shared<std::atomic_bool>(true);
    Qt::KeyboardModifiers modifiers = Qt::NoModifier;
    QPointer<QWindow> pointerCapture;
    bool pointerSequenceActive = false;
    NSString* appGroup = nil;
    NSString* inputKey = nil;
    bool attachLogged = false;
    bool drainInProgress = false;

    ~Impl() { stop(); }

    static void timerFired(CFRunLoopTimerRef, void* info) {
        auto* self = static_cast<Impl*>(info);
        if (self == nullptr || !self->alive->load(std::memory_order_acquire)) return;
        if (self->attach()) self->drain();
    }

    void start() {
        qtLoop = CFRunLoopGetCurrent();
        if (notifyQueue == nullptr)
            notifyQueue = dispatch_queue_create("dev.mosaic.qt.input", DISPATCH_QUEUE_SERIAL);
        installTimer();
        if (attach()) drain();
    }

    void installTimer() {
        if (timer != nullptr || qtLoop == nullptr) return;
        CFRunLoopTimerContext context = {0, this, nullptr, nullptr, nullptr};
        // Interval drain is the reliable path: the runner holds GCD's main
        // queue for QApplication::exec(), so dispatch_after never runs.
        timer = CFRunLoopTimerCreate(kCFAllocatorDefault,
                                     CFAbsoluteTimeGetCurrent() + 0.02,
                                     0.016, 0, 0, &Impl::timerFired, &context);
        if (timer != nullptr)
            CFRunLoopAddTimer(qtLoop, timer, kCFRunLoopCommonModes);
    }

    void stop() {
        if (alive) alive->store(false, std::memory_order_release);
        pointerCapture.clear();
        pointerSequenceActive = false;
        gKeyboardGrabWindow.clear();
        gMouseGrabWindow.clear();
        if (timer != nullptr) {
            CFRunLoopTimerInvalidate(timer);
            CFRelease(timer);
            timer = nullptr;
        }
        if (ring != nullptr && mosaic_input_ring_is_valid(ring))
            mosaic_input_ring_set_consumer_ready(ring, 0);
        if (notifyToken >= 0) {
            notify_cancel(notifyToken);
            notifyToken = -1;
        }
        if (ring != nullptr && ringLength != 0) munmap(ring, ringLength);
        ring = nullptr;
        ringLength = 0;
        qtLoop = nullptr;
    }

    bool mapRingFile(NSString* path) {
        const size_t expected = mosaic_input_ring_bytes();
        int fd = open(path.fileSystemRepresentation, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) {
            fd = open(path.fileSystemRepresentation,
                      O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
            if (fd >= 0) {
                if (ftruncate(fd, static_cast<off_t>(expected)) != 0) {
                    close(fd);
                    unlink(path.fileSystemRepresentation);
                    return false;
                }
            } else {
                fd = open(path.fileSystemRepresentation, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
                if (fd < 0) return false;
            }
        }

        struct stat attributes = {};
        if (fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode) ||
            attributes.st_size < 0) {
            close(fd);
            return false;
        }
        if (static_cast<uint64_t>(attributes.st_size) != expected) {
            if (attributes.st_size == 0 && ftruncate(fd, static_cast<off_t>(expected)) != 0) {
                close(fd);
                return false;
            }
            if (fstat(fd, &attributes) != 0 ||
                static_cast<uint64_t>(attributes.st_size) != expected) {
                close(fd);
                return false;
            }
        }

        void* address = mmap(nullptr, expected, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        close(fd);
        if (address == MAP_FAILED) return false;
        auto* mapped = static_cast<MosaicInputRing*>(address);
        if (!mosaic_input_ring_is_valid(mapped)) mosaic_input_ring_initialize(mapped);
        if (!mosaic_input_ring_is_valid(mapped)) {
            munmap(address, expected);
            return false;
        }
        ring = mapped;
        ringLength = expected;
        return true;
    }

    void installNotify() {
        if (notifyToken >= 0 || inputKey.length == 0 || qtLoop == nullptr) return;
        if (notifyQueue == nullptr)
            notifyQueue = dispatch_queue_create("dev.mosaic.qt.input", DISPATCH_QUEUE_SERIAL);
        NSString* wake = [NSString stringWithFormat:@"%s%@", kWakePrefix, inputKey];
        const auto lifetime = alive;
        CFRunLoopRef loop = qtLoop;
        __block Impl* owner = this;
        if (notify_register_dispatch(wake.UTF8String, &notifyToken, notifyQueue,
                                     ^(int token) {
                (void)token;
                if (!lifetime->load(std::memory_order_acquire) || owner == nullptr ||
                    loop == nullptr) {
                    return;
                }
                CFRunLoopPerformBlock(loop, kCFRunLoopCommonModes, ^{
                    if (!lifetime->load(std::memory_order_acquire) || owner == nullptr) return;
                    if (owner->ring != nullptr)
                        mosaic_input_ring_consumer_did_wake(owner->ring);
                    owner->drain();
                });
                CFRunLoopWakeUp(loop);
            }) != NOTIFY_STATUS_OK) {
            notifyToken = -1;
        }
    }

    bool attach() {
        if (ring != nullptr && mosaic_input_ring_is_valid(ring)) return true;

        const char* groupRaw = getenv("MOSAIC_RUNNER_APP_GROUP");
        const char* keyRaw = getenv("MOSAIC_GUEST_FRAME_KEY");
        if (groupRaw == nullptr || groupRaw[0] == '\0' || keyRaw == nullptr || keyRaw[0] == '\0')
            return false;

        appGroup = [NSString stringWithUTF8String:groupRaw];
        inputKey = [NSString stringWithUTF8String:keyRaw];
        if (!safeToken(inputKey)) return false;
        NSURL* root = [NSFileManager.defaultManager
            containerURLForSecurityApplicationGroupIdentifier:appGroup];
        if (root == nil) return false;
        NSURL* directory = [[root URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
            URLByAppendingPathComponent:@"input" isDirectory:YES];
        [NSFileManager.defaultManager createDirectoryAtURL:directory
                               withIntermediateDirectories:YES
                                                attributes:nil
                                                     error:nil];
        NSURL* path = [[directory URLByAppendingPathComponent:inputKey]
            URLByAppendingPathExtension:@"ring"];
        if (!mapRingFile(path.path)) {
            if (!attachLogged) {
                fprintf(stderr, "[MosaicQtQPA] native input ring attach failed key=%s\n",
                        inputKey.UTF8String);
                attachLogged = true;
            }
            return false;
        }

        mosaic_input_ring_set_consumer_ready(ring, 1);
        installNotify();
        fprintf(stderr, "[MosaicQtQPA] native input ring attached key=%s\n", inputKey.UTF8String);
        return true;
    }

    QString textForRecord(const MosaicInputRingRecord& record) const {
        if (record.character_length == 0) return {};
        if ((record.flags & MOSAIC_INPUT_RING_FLAG_TEXT_SIDECAR) == 0) {
            const size_t count = std::min<size_t>(record.character_length,
                                                  MOSAIC_INPUT_RING_CHARACTER_BYTES);
            return QString::fromUtf8(record.characters, static_cast<qsizetype>(count));
        }
        if (record.character_length > MOSAIC_INPUT_RING_CHARACTER_BYTES || appGroup == nil || inputKey == nil)
            return {};
        NSString* token = [[NSString alloc] initWithBytes:record.characters
                                                   length:record.character_length
                                                 encoding:NSUTF8StringEncoding];
        if (!safeToken(token)) return {};
        NSURL* root = [NSFileManager.defaultManager
            containerURLForSecurityApplicationGroupIdentifier:appGroup];
        if (root == nil) return {};
        NSURL* directory = [[root URLByAppendingPathComponent:@"MosaicRunner/input-text" isDirectory:YES]
            URLByAppendingPathComponent:inputKey isDirectory:YES];
        NSURL* path = [[directory URLByAppendingPathComponent:token] URLByAppendingPathExtension:@"utf8"];
        int fd = open(path.fileSystemRepresentation, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (fd < 0) return {};
        struct stat attributes = {};
        if (fstat(fd, &attributes) != 0 || !S_ISREG(attributes.st_mode) ||
            attributes.st_size <= 0 || static_cast<size_t>(attributes.st_size) > kMaximumTextSidecarBytes) {
            close(fd);
            unlink(path.fileSystemRepresentation);
            return {};
        }
        QByteArray bytes(static_cast<qsizetype>(attributes.st_size), Qt::Uninitialized);
        qsizetype offset = 0;
        while (offset < bytes.size()) {
            const ssize_t count = read(fd, bytes.data() + offset,
                                       static_cast<size_t>(bytes.size() - offset));
            if (count <= 0) break;
            offset += static_cast<qsizetype>(count);
        }
        close(fd);
        unlink(path.fileSystemRepresentation);
        return offset == bytes.size() ? QString::fromUtf8(bytes) : QString{};
    }

    void flushPendingWindowSystemEvents() const {
        if (QCoreApplication::instance() != nullptr && !QCoreApplication::closingDown())
            QWindowSystemInterface::flushWindowSystemEvents();
    }

    void dispatchPointerRecord(const MosaicInputRingRecord& record,
                               Qt::KeyboardModifiers recordModifiers) {
        const QPointF global(record.x, record.y);
        // Preserve one owner for an entire press/release sequence. A QMenu may
        // acquire the platform mouse grab while the MouseDown that opened it is
        // still being delivered. The matching MouseUp must remain with the
        // original capture owner. If that owner disappears mid-gesture, drop
        // the remaining records until all buttons are released rather than
        // synthesizing a release into an unrelated top-level window.
        QWindow* window = nullptr;
        if (pointerSequenceActive) {
            window = pointerCapture.data();
            if (window == nullptr) {
                if (record.kind == MOSAIC_INPUT_RING_KIND_MOUSE_UP && record.buttons == 0)
                    pointerSequenceActive = false;
                return;
            }
        } else {
            window = gMouseGrabWindow.data();
            if (window == nullptr) window = pointerWindowAt(global);
        }
        if (window == nullptr) return;
        const QPointF local = global - QPointF(window->position());

        switch (record.kind) {
            case MOSAIC_INPUT_RING_KIND_MOUSE_MOVE:
                QWindowSystemInterface::handleMouseEvent(
                    window, local, global, qtButtons(record.buttons), Qt::NoButton,
                    QEvent::MouseMove, recordModifiers);
                break;
            case MOSAIC_INPUT_RING_KIND_MOUSE_DOWN:
                if (!pointerSequenceActive) {
                    pointerCapture = window;
                    pointerSequenceActive = true;
                }
                if (!window->flags().testFlag(Qt::WindowDoesNotAcceptFocus) &&
                    window->type() != Qt::Popup && window->type() != Qt::ToolTip &&
                    window->type() != Qt::SplashScreen) {
                    QWindowSystemInterface::handleFocusWindowChanged(window);
                }
                QWindowSystemInterface::handleMouseEvent(
                    window, local, global, qtButtons(record.buttons), qtButton(record.button),
                    QEvent::MouseButtonPress, recordModifiers);
                break;
            case MOSAIC_INPUT_RING_KIND_MOUSE_UP:
                QWindowSystemInterface::handleMouseEvent(
                    window, local, global, qtButtons(record.buttons), qtButton(record.button),
                    QEvent::MouseButtonRelease, recordModifiers);
                if (record.buttons == 0) {
                    pointerCapture.clear();
                    pointerSequenceActive = false;
                }
                break;
            case MOSAIC_INPUT_RING_KIND_SCROLL: {
                const QPoint pixelDelta(qRound(record.delta_x), qRound(record.delta_y));
                QWindowSystemInterface::handleWheelEvent(
                    window, local, global, pixelDelta, QPoint(), recordModifiers,
                    Qt::ScrollUpdate, Qt::MouseEventNotSynthesized);
                break;
            }
            default:
                break;
        }
    }

    void dispatchRecord(const MosaicInputRingRecord& record) {
        if (!std::isfinite(record.x) || !std::isfinite(record.y) ||
            !std::isfinite(record.delta_x) || !std::isfinite(record.delta_y)) return;
        const Qt::KeyboardModifiers recordModifiers = qtModifiers(record.modifiers);

        switch (record.kind) {
            case MOSAIC_INPUT_RING_KIND_MOUSE_MOVE:
            case MOSAIC_INPUT_RING_KIND_MOUSE_DOWN:
            case MOSAIC_INPUT_RING_KIND_MOUSE_UP:
            case MOSAIC_INPUT_RING_KIND_SCROLL:
                dispatchPointerRecord(record, recordModifiers);
                break;
            case MOSAIC_INPUT_RING_KIND_FLAGS_CHANGED:
                modifiers = recordModifiers;
                break;
            case MOSAIC_INPUT_RING_KIND_KEY_DOWN:
            case MOSAIC_INPUT_RING_KIND_KEY_UP: {
                QWindow* window = gKeyboardGrabWindow.data();
                if (window == nullptr) window = inputWindow();
                if (window == nullptr) return;
                modifiers = recordModifiers;
                const QString text = textForRecord(record);
                const int key = qtKeyForMacVirtualKey(record.key_code, text);
                const QEvent::Type type = record.kind == MOSAIC_INPUT_RING_KIND_KEY_DOWN
                    ? QEvent::KeyPress : QEvent::KeyRelease;
                QWindowSystemInterface::handleExtendedKeyEvent(
                    window, type, key, modifiers,
                    record.key_code, record.key_code, record.modifiers,
                    text, record.is_repeat != 0, 1);
                break;
            }
            default:
                break;
        }
    }

    void drain() {
        if (drainInProgress || ring == nullptr || !mosaic_input_ring_is_valid(ring)) return;
        drainInProgress = true;

        MosaicInputRingRecord record = {};
        size_t drained = 0;
        while (drained < MOSAIC_INPUT_RING_CAPACITY && ring != nullptr &&
               mosaic_input_ring_is_valid(ring) && mosaic_input_ring_pop(ring, &record)) {
            dispatchRecord(record);
            ++drained;

            // QWindowSystemInterface delivery is re-entrant: enter/leave, focus or mouse
            // handlers can close a transient QWindow or enter a nested event loop
            // (QMenu/QDialog::exec). Never hold the drain guard across the flush: a
            // nested loop must be allowed to drain newly produced input while this
            // outer frame is suspended. The ring read index is authoritative, so when
            // the outer frame resumes it simply continues after whatever the nested
            // drain already consumed.
            drainInProgress = false;
            flushPendingWindowSystemEvents();
            drainInProgress = true;
        }

        if (ring != nullptr && mosaic_input_ring_is_valid(ring) &&
            mosaic_input_ring_pending(ring) == 0) {
            (void)mosaic_input_ring_prepare_consumer_sleep(ring);
        }
        drainInProgress = false;
    }
};

MosaicQtInputPump::MosaicQtInputPump() : impl_(std::make_shared<Impl>()) {}
MosaicQtInputPump::~MosaicQtInputPump() = default;
void MosaicQtInputPump::start() { impl_->start(); }
void MosaicQtInputPump::stop() { impl_->stop(); }
