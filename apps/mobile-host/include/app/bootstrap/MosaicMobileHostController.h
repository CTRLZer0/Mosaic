/*
 * Mosaic — shared mobile host routing contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: presentation-neutral entry points shared by iPad and iPhone shells.
 * Changelog:
 * - 2026-08-29: initial iPad/iPhone host contract.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@protocol MosaicMobileHostController <NSObject>

- (void)importExternalURLs:(NSArray<NSURL*>*)urls;
- (void)runAutomationForBundleIdentifier:(nullable NSString*)bundleIdentifier
                              importPath:(nullable NSString*)importPath;
- (BOOL)handleMosaicLaunchURL:(NSURL*)url;

@end

NS_ASSUME_NONNULL_END
