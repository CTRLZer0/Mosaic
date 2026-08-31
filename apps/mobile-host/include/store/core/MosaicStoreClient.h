/*
 * Mosaic — Mac App Store network client.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Public App Store chart, search, lookup, reviews and artwork access.
 * Changelog: 2026-08-27 — initial discovery/detail client.
 */
#pragma once

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICStoreChart) {
    MOSAICStoreChartTrending = 0,
    MOSAICStoreChartTopFree,
    MOSAICStoreChartTopPaid,
    MOSAICStoreChartTopGrossing,
};

typedef void (^MOSAICStoreAppsCompletion)(
    NSArray<NSDictionary<NSString*, id>*>* apps,
    NSError* _Nullable error);
typedef void (^MOSAICStoreAppCompletion)(
    NSDictionary<NSString*, id>* _Nullable app,
    NSError* _Nullable error);
typedef void (^MOSAICStoreReviewsCompletion)(
    NSArray<NSDictionary<NSString*, id>*>* reviews,
    NSError* _Nullable error);
typedef void (^MOSAICStoreImageCompletion)(UIImage* _Nullable image);

@interface MosaicStoreClient : NSObject

@property(nonatomic, copy, readonly) NSString* countryCode;

- (instancetype)initWithCountryCode:(NSString*)countryCode NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;

- (nullable NSURLSessionDataTask*)fetchChart:(MOSAICStoreChart)chart
                                      genreID:(nullable NSNumber*)genreID
                                   completion:(MOSAICStoreAppsCompletion)completion;

- (nullable NSURLSessionDataTask*)searchForQuery:(NSString*)query
                                       completion:(MOSAICStoreAppsCompletion)completion;

- (nullable NSURLSessionDataTask*)lookupAppWithID:(NSNumber*)adamID
                                        completion:(MOSAICStoreAppCompletion)completion;

- (nullable NSURLSessionDataTask*)fetchReviewsForAppID:(NSNumber*)adamID
                                             completion:(MOSAICStoreReviewsCompletion)completion;

- (nullable NSURLSessionDataTask*)loadImageAtURLString:(nullable NSString*)urlString
                                            completion:(MOSAICStoreImageCompletion)completion;

@end

NS_ASSUME_NONNULL_END
