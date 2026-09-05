/*
 * Mosaic — reusable presentation-theme contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <UIKit/UIKit.h>
#import "MosaicMobileHostController.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicPresentationThemeDescriptor : NSObject
@property(nonatomic, copy, readonly) NSString* identifier;
@property(nonatomic, copy, readonly) NSString* displayName;
@property(nonatomic, copy, readonly) NSString* summary;
@property(nonatomic, copy, readonly) NSString* symbolName;
@property(nonatomic, assign, readonly) NSInteger sortOrder;
- (instancetype)initWithIdentifier:(NSString*)identifier
                       displayName:(NSString*)displayName
                           summary:(NSString*)summary
                        symbolName:(NSString*)symbolName
                         sortOrder:(NSInteger)sortOrder NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;
@end
@protocol MosaicPresentationThemeProvider <NSObject>
@property(nonatomic, strong, readonly) MosaicPresentationThemeDescriptor* descriptor;

- (UIViewController<MosaicMobileHostController>*)makeHostControllerForWindowScene:(UIWindowScene*)windowScene;

@optional
/// Allows a theme to opt out of unsupported scene/device classes without changing bootstrap.
- (BOOL)supportsWindowScene:(UIWindowScene*)windowScene;
/// External displays may use a different shell than the primary iPad/iPhone experience.
- (UIViewController<MosaicMobileHostController>*)makeExternalDisplayHostControllerForWindowScene:(UIWindowScene*)windowScene;
/// Optional phone-side control experience for a connected external Mosaic desktop.
- (UIViewController*)makeExternalDisplayControlController;
/// Optional artwork owned by the theme and embedded in the neutral first-run chooser.
- (nullable UIView*)makeSelectionPreviewView;
/// Optional semantic visual hook for themes that share Mosaic's component tree.
/// Providers with fully custom UI can ignore it.
- (void)applyVisualStyleToView:(UIView*)view;
/// Optional renderer for system-symbol chrome. Brand/application artwork never routes here.
- (nullable UIImage*)imageForSystemSymbol:(NSString*)symbolName
                              visualRole:(NSString*)visualRole
                             accentColor:(UIColor*)accentColor
                                    size:(CGSize)size
                      symbolMaxDimension:(CGFloat)symbolMaxDimension;
/// Lifecycle hooks for themes that own transient presentation resources.
- (void)presentationThemeWillActivate;
- (void)presentationThemeDidDeactivate;
@end

FOUNDATION_EXPORT BOOL MosaicPresentationThemeIdentifierIsValid(NSString* identifier);

NS_ASSUME_NONNULL_END
