/*
 * Mosaic — reusable desktop window chrome.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: movable/resizable desktop window shared by Library and guest applications.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@class MosaicDesktopWindowView;

@protocol MosaicDesktopWindowViewDelegate <NSObject>
- (void)desktopWindowDidRequestFocus:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestMinimize:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestToggleZoom:(MosaicDesktopWindowView*)window;
- (void)desktopWindowDidRequestClose:(MosaicDesktopWindowView*)window;
@end

@interface MosaicDesktopWindowView : UIView

- (instancetype)initWithTitle:(NSString*)title icon:(nullable UIImage*)icon;

@property(nonatomic, weak, nullable) id<MosaicDesktopWindowViewDelegate> delegate;
@property(nonatomic, copy) NSString* windowIdentifier;
@property(nonatomic, copy, nullable) NSString* representedEntryID;
@property(nonatomic, readonly) UIView* contentView;
@property(nonatomic, readonly) UILabel* titleLabel;
@property(nonatomic, assign, getter=isZoomed) BOOL zoomed;
@property(nonatomic, assign, getter=isMinimized) BOOL minimized;
@property(nonatomic, assign) CGSize minimumWindowSize;

- (void)setWindowTitle:(NSString*)title icon:(nullable UIImage*)icon;
- (void)clampToDesktopBounds:(CGRect)desktopBounds;

@end

NS_ASSUME_NONNULL_END
