/*
 * Mosaic — reusable desktop window chrome.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: movable/resizable desktop window shared by Library and guest applications.
 * Changelog:
 * - 2026-09-01: separate native fullscreen requests from desktop zoom/maximize.
 * - 2026-08-28: separate workspace-hidden state from minimize/explicit visibility.
 * - 2026-08-28: expose Space membership and move completion for workspace management.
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
@optional
/// The green window control maps to macOS native fullscreen semantics. Zoom is
/// intentionally a separate operation so edge snapping can maximize a window
/// without creating or switching Spaces.
- (void)desktopWindowDidRequestToggleFullscreen:(MosaicDesktopWindowView*)window;
- (void)desktopWindow:(MosaicDesktopWindowView*)window didFinishMovingWithFrame:(CGRect)frame;
@end

@interface MosaicDesktopWindowView : UIView

- (instancetype)initWithTitle:(NSString*)title icon:(nullable UIImage*)icon;

@property(nonatomic, weak, nullable) id<MosaicDesktopWindowViewDelegate> delegate;
@property(nonatomic, copy) NSString* windowIdentifier;
@property(nonatomic, copy, nullable) NSString* representedEntryID;
/// Stable presentation Space identity. Moving a window never duplicates or
/// reassigns the underlying guest process.
@property(nonatomic, copy) NSString* spaceIdentifier;
/// YES only when the workspace coordinator hid this window while switching
/// Spaces. It is intentionally independent from `minimized` and from explicit
/// presenter-owned `hidden` state.
@property(nonatomic, assign, getter=isWorkspaceHidden) BOOL workspaceHidden;
@property(nonatomic, readonly) UIView* contentView;
@property(nonatomic, readonly) UILabel* titleLabel;
@property(nonatomic, assign, getter=isZoomed) BOOL zoomed;
@property(nonatomic, assign, getter=isMinimized) BOOL minimized;
@property(nonatomic, assign) CGSize minimumWindowSize;

- (void)setWindowTitle:(NSString*)title icon:(nullable UIImage*)icon;
- (void)clampToDesktopBounds:(CGRect)desktopBounds;

@end

NS_ASSUME_NONNULL_END