/*
 * Mosaic — session-scoped clipboard history.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

extern NSNotificationName const MOSAICClipboardHistoryDidChangeNotification;

@interface MosaicClipboardHistory : NSObject
- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;
@property(class, nonatomic, readonly) MosaicClipboardHistory* sharedHistory;
@property(nonatomic, copy, readonly) NSArray<NSString*>* items;

- (void)recordText:(NSString*)text;
- (void)captureCurrentPasteboard;
- (void)useText:(NSString*)text;
- (void)clearHistory;
@end

NS_ASSUME_NONNULL_END
