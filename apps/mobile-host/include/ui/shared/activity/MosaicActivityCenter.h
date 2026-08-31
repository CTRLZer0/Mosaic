/*
 * Mosaic — activity center.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: non-modal progress and background operation history.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MosaicActivityCenterDidChangeNotification;

typedef NS_ENUM(NSInteger, MosaicActivityState) {
    MosaicActivityStateRunning = 0,
    MosaicActivityStateSucceeded,
    MosaicActivityStateFailed,
};

@interface MosaicActivityItem : NSObject
@property(nonatomic, copy) NSString* identifier;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* detail;
@property(nonatomic, strong) NSDate* startedAt;
@property(nonatomic, strong, nullable) NSDate* finishedAt;
@property(nonatomic, assign) double progress;
@property(nonatomic, assign) MosaicActivityState state;
@end

@interface MosaicActivityCenter : NSObject
+ (instancetype)sharedCenter;
@property(nonatomic, readonly) NSArray<MosaicActivityItem*>* items;
- (NSString*)beginActivityWithTitle:(NSString*)title detail:(NSString*)detail;
- (void)updateActivity:(NSString*)identifier progress:(double)progress detail:(nullable NSString*)detail;
- (void)finishActivity:(NSString*)identifier success:(BOOL)success detail:(nullable NSString*)detail;
- (void)clearFinishedActivities;
@end

@interface MosaicActivityCenterController : UITableViewController
@end

NS_ASSUME_NONNULL_END
