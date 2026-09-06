/*
 * Mosaic — canonical host clipboard broker and session history.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The iOS host owns UIPasteboard access. Guest backends exchange only the
 * canonical text state through MosaicClipboardTransport and never maintain an
 * independent host clipboard cache.
 */
#import "MosaicClipboardHistory.h"
#import "MosaicClipboardTransport.h"

#import <UIKit/UIKit.h>
#import <notify.h>

static constexpr NSUInteger kMosaicClipboardHistoryLimit = 30;
static constexpr NSUInteger kMosaicClipboardHistoryMaximumBytes = 64 * 1024;

@interface MosaicClipboardHistory ()
@property(nonatomic, strong) NSMutableArray<NSString*>* mutableItems;
@property(nonatomic, assign) int transportNotificationToken;
@property(nonatomic, assign) BOOL applyingTransportChange;
- (instancetype)initPrivate;
@end

@implementation MosaicClipboardHistory

+ (MosaicClipboardHistory*)sharedHistory {
    static MosaicClipboardHistory* history;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ history = [[self alloc] initPrivate]; });
    return history;
}

- (instancetype)initPrivate {
    self = [super init];
    if (self == nil) return nil;
    _mutableItems = [NSMutableArray array];
    _transportNotificationToken = NOTIFY_TOKEN_INVALID;

    NSString* shared = MOSAICClipboardTransportReadString();
    if (shared.length > 0) [self recordText:shared];

    __weak __typeof__(self) weakSelf = self;
    const uint32_t status = notify_register_dispatch(
        MOSAICClipboardTransportDarwinNotification, &_transportNotificationToken,
        dispatch_get_main_queue(), ^(int token) {
            (void)token;
            [weakSelf transportDidChange];
        });
    if (status != NOTIFY_STATUS_OK) _transportNotificationToken = NOTIFY_TOKEN_INVALID;

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(pasteboardChanged:)
                                               name:UIPasteboardChangedNotification
                                             object:UIPasteboard.generalPasteboard];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    if (_transportNotificationToken != NOTIFY_TOKEN_INVALID) notify_cancel(_transportNotificationToken);
}

- (NSArray<NSString*>*)items {
    @synchronized (self) { return [self.mutableItems copy]; }
}

- (void)recordText:(NSString*)text {
    if (![text isKindOfClass:NSString.class] || text.length == 0) return;
    NSData* encoded = [text dataUsingEncoding:NSUTF8StringEncoding];
    if (encoded.length == 0 || encoded.length > kMosaicClipboardHistoryMaximumBytes) return;
    @synchronized (self) {
        [self.mutableItems removeObject:text];
        [self.mutableItems insertObject:[text copy] atIndex:0];
        if (self.mutableItems.count > kMosaicClipboardHistoryLimit) {
            [self.mutableItems removeObjectsInRange:NSMakeRange(
                kMosaicClipboardHistoryLimit,
                self.mutableItems.count - kMosaicClipboardHistoryLimit)];
        }
    }
}

- (void)transportDidChange {
    NSString* text = MOSAICClipboardTransportReadString();
    if (text == nil) return;
    [self recordText:text];

    // A guest copy becomes the iOS clipboard immediately. The guard prevents
    // our UIPasteboard notification from publishing the same value back again.
    self.applyingTransportChange = YES;
    UIPasteboard.generalPasteboard.string = text;
    self.applyingTransportChange = NO;
}

- (void)pasteboardChanged:(NSNotification*)notification {
    (void)notification;
    if (self.applyingTransportChange ||
        UIApplication.sharedApplication.applicationState != UIApplicationStateActive) return;
    NSString* text = UIPasteboard.generalPasteboard.string;
    if (text == nil) return;
    [self recordText:text];
    NSString* shared = MOSAICClipboardTransportReadString();
    if (![shared isEqualToString:text]) {
        (void)MOSAICClipboardTransportWriteString(text, @"host");
    }
}

- (NSString*)currentTextUserInitiated {
    // Reading the system pasteboard is deliberately done only from a user
    // action (Paste / opening history), not by background polling.
    UIPasteboard* pasteboard = UIPasteboard.generalPasteboard;
    NSString* text = pasteboard.hasStrings ? pasteboard.string : nil;
    if (text != nil) {
        [self recordText:text];
        NSString* shared = MOSAICClipboardTransportReadString();
        if (![shared isEqualToString:text]) {
            (void)MOSAICClipboardTransportWriteString(text, @"host.user");
        }
        return text;
    }

    text = MOSAICClipboardTransportReadString();
    if (text != nil) [self recordText:text];
    return text;
}

- (void)captureCurrentPasteboard {
    (void)[self currentTextUserInitiated];
}

- (void)useText:(NSString*)text {
    if (text.length == 0) return;
    [self recordText:text];
    self.applyingTransportChange = YES;
    UIPasteboard.generalPasteboard.string = text;
    self.applyingTransportChange = NO;
    (void)MOSAICClipboardTransportWriteString(text, @"history");
}

- (void)clearHistory {
    @synchronized (self) { [self.mutableItems removeAllObjects]; }
}

@end
