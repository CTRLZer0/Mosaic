/*
 * Mosaic — compatibility doctor.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: explainable, app-agnostic compatibility analysis for imported guests.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@class MOSAICLibraryEntry;

typedef NS_ENUM(NSInteger, MosaicCompatibilityFindingSeverity) {
    MosaicCompatibilityFindingSeverityInfo = 0,
    MosaicCompatibilityFindingSeveritySuccess,
    MosaicCompatibilityFindingSeverityWarning,
    MosaicCompatibilityFindingSeverityError,
};

@interface MosaicCompatibilityFinding : NSObject
@property(nonatomic, assign) MosaicCompatibilityFindingSeverity severity;
@property(nonatomic, copy) NSString* title;
@property(nonatomic, copy) NSString* detail;
@property(nonatomic, copy) NSString* symbolName;
@end

@interface MosaicCompatibilityReport : NSObject
@property(nonatomic, assign) NSInteger score;
@property(nonatomic, copy) NSString* summary;
@property(nonatomic, copy) NSArray<MosaicCompatibilityFinding*>* findings;
@property(nonatomic, assign) uint64_t bundleSize;
@property(nonatomic, assign) NSUInteger frameworkCount;
@property(nonatomic, assign) NSUInteger pluginCount;
@end

@interface MosaicCompatibilityDoctor : NSObject
+ (instancetype)sharedDoctor;
- (MosaicCompatibilityReport*)analyzeEntry:(MOSAICLibraryEntry*)entry;
@end

@interface MosaicCompatibilityDoctorController : UITableViewController
- (instancetype)initWithEntry:(MOSAICLibraryEntry*)entry;
@end

NS_ASSUME_NONNULL_END
