/*
 * Mosaic — desktop application icons.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: user-selected application icons shown directly on the desktop.
 */
#import <UIKit/UIKit.h>

@class MOSAICLibraryEntry;
@class MosaicDesktopIconGridView;

NS_ASSUME_NONNULL_BEGIN

@protocol MosaicDesktopIconGridViewDelegate <NSObject>
- (void)desktopIconGrid:(MosaicDesktopIconGridView*)grid
       didActivateEntry:(MOSAICLibraryEntry*)entry;
@end

@interface MosaicDesktopIconGridView : UIView
@property(nonatomic, weak, nullable) id<MosaicDesktopIconGridViewDelegate> delegate;
- (void)reloadEntries;
@end

NS_ASSUME_NONNULL_END
