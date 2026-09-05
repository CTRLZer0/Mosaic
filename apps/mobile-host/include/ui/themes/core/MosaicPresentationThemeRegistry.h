/*
 * Mosaic — presentation-theme registry and persisted selection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>
#import "MosaicPresentationTheme.h"

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MosaicPresentationThemeDidChangeNotification;
FOUNDATION_EXPORT NSString* const MosaicPresentationThemeDefaultsKey;
/// Re-applies the active provider's semantic styling to a reused/stateful view.
FOUNDATION_EXPORT void MosaicApplyActivePresentationVisualStyleToView(UIView* view);
FOUNDATION_EXPORT void MosaicApplyActivePresentationVisualStyleToViewTree(UIView* view);

@interface MosaicPresentationThemeRegistry : NSObject
+ (instancetype)sharedRegistry;
@property(nonatomic, copy, readonly) NSArray<id<MosaicPresentationThemeProvider>>* providers;
@property(nonatomic, readonly) BOOL hasExplicitSelection;
@property(nonatomic, copy, readonly, nullable) NSString* selectedThemeIdentifier;
@property(nonatomic, strong, readonly, nullable) id<MosaicPresentationThemeProvider> selectedProvider;
@property(nonatomic, strong, readonly, nullable) id<MosaicPresentationThemeProvider> activeProvider;
- (void)registerProvider:(id<MosaicPresentationThemeProvider>)provider;
- (NSArray<id<MosaicPresentationThemeProvider>>*)providersForWindowScene:(UIWindowScene*)windowScene;
- (nullable id<MosaicPresentationThemeProvider>)selectedProviderForWindowScene:(UIWindowScene*)windowScene;
- (nullable id<MosaicPresentationThemeProvider>)activeProviderForWindowScene:(UIWindowScene*)windowScene;
- (void)markProviderActive:(id<MosaicPresentationThemeProvider>)provider;
- (nullable id<MosaicPresentationThemeProvider>)providerForIdentifier:(NSString*)identifier;
- (BOOL)selectThemeIdentifier:(NSString*)identifier error:(NSError**)error;
@end

NS_ASSUME_NONNULL_END
