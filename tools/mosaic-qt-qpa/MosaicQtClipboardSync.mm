/*
 * Mosaic — Qt QPA unified clipboard synchronization.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bridges QClipboard through Mosaic's canonical cross-process clipboard
 * transport. The host process alone bridges that state to UIPasteboard.
 */
#import <Foundation/Foundation.h>
#import <notify.h>

#import "MosaicClipboardTransport.h"

#include <QtCore/QCoreApplication>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <cstdio>
#include <dispatch/dispatch.h>

namespace {

QString SharedClipboardText() {
    NSString* value = MOSAICClipboardTransportReadString();
    if (![value isKindOfClass:NSString.class]) return {};
    const char* utf8 = value.UTF8String;
    return utf8 != nullptr ? QString::fromUtf8(utf8) : QString{};
}

bool SetSharedClipboardText(const QString& text) {
    const QByteArray utf8 = text.toUtf8();
    NSString* value = [[NSString alloc] initWithBytes:utf8.constData()
                                              length:static_cast<NSUInteger>(utf8.size())
                                            encoding:NSUTF8StringEncoding];
    if (value == nil) return false;
    return MOSAICClipboardTransportWriteString(value, @"qt");
}

class ClipboardSynchronizer final : public QObject {
public:
    ClipboardSynchronizer(QClipboard* clipboard, QObject* parent)
        : QObject(parent), clipboard_(clipboard) {
        if (clipboard_ == nullptr) return;

        const QString sharedText = SharedClipboardText();
        if (!sharedText.isNull() && sharedText != clipboard_->text()) {
            applyingSharedChange_ = true;
            clipboard_->setText(sharedText, QClipboard::Clipboard);
            applyingSharedChange_ = false;
        } else if (!clipboard_->text().isEmpty()) {
            SetSharedClipboardText(clipboard_->text());
        }
        lastSharedText_ = SharedClipboardText();

        QObject::connect(clipboard_, &QClipboard::dataChanged, this, [this] {
            if (applyingSharedChange_ || clipboard_ == nullptr) return;
            const QString text = clipboard_->text(QClipboard::Clipboard);
            if (SetSharedClipboardText(text)) lastSharedText_ = text;
        });

        QPointer<ClipboardSynchronizer> self(this);
        const uint32_t status = notify_register_dispatch(
            MOSAICClipboardTransportDarwinNotification, &notificationToken_,
            dispatch_get_main_queue(), ^(int token) {
                (void)token;
                if (self) self->pullSharedClipboard();
            });
        if (status != NOTIFY_STATUS_OK) notificationToken_ = NOTIFY_TOKEN_INVALID;
    }

    ~ClipboardSynchronizer() override {
        if (notificationToken_ != NOTIFY_TOKEN_INVALID) {
            notify_cancel(notificationToken_);
            notificationToken_ = NOTIFY_TOKEN_INVALID;
        }
    }

private:
    void pullSharedClipboard() {
        if (clipboard_ == nullptr || applyingSharedChange_) return;
        const QString sharedText = SharedClipboardText();
        if (sharedText == lastSharedText_) return;
        lastSharedText_ = sharedText;
        if (sharedText == clipboard_->text(QClipboard::Clipboard)) return;
        applyingSharedChange_ = true;
        clipboard_->setText(sharedText, QClipboard::Clipboard);
        applyingSharedChange_ = false;
    }

    QClipboard* clipboard_ = nullptr;
    int notificationToken_ = NOTIFY_TOKEN_INVALID;
    QString lastSharedText_;
    bool applyingSharedChange_ = false;
};

void InstallClipboardSynchronization() {
    auto* application = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (application == nullptr) return;
    QClipboard* clipboard = QGuiApplication::clipboard();
    if (clipboard == nullptr) return;
    auto* synchronizer = new ClipboardSynchronizer(clipboard, application);
    (void)synchronizer;
    std::fprintf(stderr, "[MosaicQtQPA] unified Mosaic clipboard synchronization enabled\n");
}

}  // namespace

Q_COREAPP_STARTUP_FUNCTION(InstallClipboardSynchronization)
