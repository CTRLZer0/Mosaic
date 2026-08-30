/*
 * Mosaic — Qt QPA native clipboard synchronization.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bridges QClipboard text to the host UIPasteboard without routing Qt
 * through NSPasteboard/qcocoa. UIKit is resolved dynamically so the exact-minor
 * QPA facade remains buildable against a macOS Qt SDK before Mosaic patches the
 * guest image for iOS.
 */
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QObject>
#include <QtCore/QTimer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <cstdio>

namespace {

id HostGeneralPasteboard() {
    Class cls = NSClassFromString(@"UIPasteboard");
    SEL selector = sel_registerName("generalPasteboard");
    if (cls == Nil || ![cls respondsToSelector:selector]) return nil;
    return ((id (*)(id, SEL))objc_msgSend)((id)cls, selector);
}

QString HostClipboardText() {
    id pasteboard = HostGeneralPasteboard();
    SEL selector = sel_registerName("string");
    if (pasteboard == nil || ![pasteboard respondsToSelector:selector]) return {};
    id value = ((id (*)(id, SEL))objc_msgSend)(pasteboard, selector);
    if (![value isKindOfClass:NSString.class]) return {};
    const char* utf8 = [(NSString*)value UTF8String];
    return utf8 != nullptr ? QString::fromUtf8(utf8) : QString{};
}

bool SetHostClipboardText(const QString& text) {
    id pasteboard = HostGeneralPasteboard();
    SEL selector = sel_registerName("setString:");
    if (pasteboard == nil || ![pasteboard respondsToSelector:selector]) return false;
    const QByteArray utf8 = text.toUtf8();
    NSString* value = [[NSString alloc] initWithBytes:utf8.constData()
                                              length:static_cast<NSUInteger>(utf8.size())
                                            encoding:NSUTF8StringEncoding];
    if (value == nil) return false;
    ((void (*)(id, SEL, id))objc_msgSend)(pasteboard, selector, value);
    return true;
}

class ClipboardSynchronizer final : public QObject {
public:
    ClipboardSynchronizer(QClipboard* clipboard, QObject* parent)
        : QObject(parent), clipboard_(clipboard) {
        if (clipboard_ == nullptr) return;

        const QString hostText = HostClipboardText();
        if (!hostText.isNull() && hostText != clipboard_->text()) {
            applyingHostChange_ = true;
            clipboard_->setText(hostText, QClipboard::Clipboard);
            applyingHostChange_ = false;
        } else if (!clipboard_->text().isEmpty()) {
            SetHostClipboardText(clipboard_->text());
        }
        lastHostText_ = HostClipboardText();

        QObject::connect(clipboard_, &QClipboard::dataChanged, this, [this] {
            if (applyingHostChange_ || clipboard_ == nullptr) return;
            const QString text = clipboard_->text(QClipboard::Clipboard);
            if (SetHostClipboardText(text)) lastHostText_ = text;
        });

        timer_.setParent(this);
        timer_.setInterval(350);
        timer_.setTimerType(Qt::CoarseTimer);
        QObject::connect(&timer_, &QTimer::timeout, this, [this] { pullHostClipboard(); });
        timer_.start();
    }

private:
    void pullHostClipboard() {
        if (clipboard_ == nullptr || applyingHostChange_) return;
        const QString hostText = HostClipboardText();
        if (hostText == lastHostText_) return;
        lastHostText_ = hostText;
        if (hostText == clipboard_->text(QClipboard::Clipboard)) return;
        applyingHostChange_ = true;
        clipboard_->setText(hostText, QClipboard::Clipboard);
        applyingHostChange_ = false;
    }

    QClipboard* clipboard_ = nullptr;
    QTimer timer_;
    QString lastHostText_;
    bool applyingHostChange_ = false;
};

void InstallClipboardSynchronization() {
    auto* application = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (application == nullptr) return;
    QClipboard* clipboard = QGuiApplication::clipboard();
    if (clipboard == nullptr) return;
    auto* synchronizer = new ClipboardSynchronizer(clipboard, application);
    (void)synchronizer;
    std::fprintf(stderr, "[MosaicQtQPA] native UIPasteboard synchronization enabled\n");
}

}  // namespace

Q_COREAPP_STARTUP_FUNCTION(InstallClipboardSynchronization)
