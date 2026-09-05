/*
 * Mosaic — presentation-neutral library/import/deep-link routing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>

@class MOSAICLibraryEntry;

NS_ASSUME_NONNULL_BEGIN

typedef void (^MosaicPresentationLaunchRequest)(MOSAICLibraryEntry* entry);
typedef void (^MosaicPresentationImportProgress)(NSUInteger completedItems,
                                                  NSUInteger totalItems,
                                                  double currentItemFraction);
typedef void (^MosaicPresentationImportCompletion)(NSArray<MOSAICLibraryEntry*>* imported,
                                                    NSArray<NSError*>* errors);

@interface MosaicPresentationRoutingCoordinator : NSObject
- (instancetype)initWithLaunchRequest:(MosaicPresentationLaunchRequest)launchRequest
                    libraryDidChange:(dispatch_block_t)libraryDidChange NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;
- (nullable MOSAICLibraryEntry*)entryForIdentifier:(NSString*)entryIdentifier;
- (nullable MOSAICLibraryEntry*)entryForBundleIdentifier:(NSString*)bundleIdentifier;
- (void)importExternalURLs:(NSArray<NSURL*>*)urls
                  progress:(nullable MosaicPresentationImportProgress)progress
                completion:(nullable MosaicPresentationImportCompletion)completion;
- (void)runAutomationForBundleIdentifier:(nullable NSString*)bundleIdentifier
                              importPath:(nullable NSString*)importPath;
- (BOOL)handleMosaicLaunchURL:(NSURL*)url;
@end

NS_ASSUME_NONNULL_END
