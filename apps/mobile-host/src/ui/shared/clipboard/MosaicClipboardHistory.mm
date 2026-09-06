/*
 * Mosaic — session-scoped clipboard history.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicClipboardHistory.h"

#import <UIKit/UIKit.h>

NSNotificationName const MOSAICClipboardHistoryDidChangeNotification = @"MOSAICClipboardHistoryDidChange";

static constexpr NSUInteger kMosaicClipboardHistoryLimit = 30;
static constexpr NSUInteger kMosaicClipboardHistoryMaximumBytes = 64 * 1024;

@interface MosaicClipboardHistory ()
@property(nonatomic, strong) NSMutableArray<NSString*>* mutableItems;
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
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(pasteboardChanged:)
                                               name:UIPasteboardChangedNotification
                                             object:UIPasteboard.generalPasteboard];
    return self;
}

- (void)dealloc { [NSNotificationCenter.defaultCenter removeObserver:self]; }

- (NSArray<NSString*>*)items {
    @synchronized (self) { return [self.mutableItems copy]; }
}

- (void)pasteboardChanged:(NSNotification*)notification {
    (void)notification;
    if (UIApplication.sharedApplication.applicationState != UIApplicationStateActive) return;
    NSString* text = UIPasteboard.generalPasteboard.string;
    if (text != nil) [self recordText:text];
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
    [NSNotificationCenter.defaultCenter
        postNotificationName:MOSAICClipboardHistoryDidChangeNotification object:self];
}

- (void)captureCurrentPasteboard {
    UIPasteboard* pasteboard = UIPasteboard.generalPasteboard;
    if (!pasteboard.hasStrings) return;
    NSString* text = pasteboard.string;
    if (text != nil) [self recordText:text];
}

- (void)useText:(NSString*)text {
    if (text.length == 0) return;
    [self recordText:text];
    if (![UIPasteboard.generalPasteboard.string isEqualToString:text]) {
        UIPasteboard.generalPasteboard.string = text;
    }
}

- (void)clearHistory {
    BOOL changed = NO;
    @synchronized (self) {
        changed = self.mutableItems.count > 0;
        [self.mutableItems removeAllObjects];
    }
    if (changed) {
        [NSNotificationCenter.defaultCenter
            postNotificationName:MOSAICClipboardHistoryDidChangeNotification object:self];
    }
}

@end
