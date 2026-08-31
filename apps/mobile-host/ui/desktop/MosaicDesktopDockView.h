/*
 * Mosaic — desktop application dock.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: reusable macOS/iPadOS-style application dock presentation.
 * Changelog:
 * - 2026-08-29: expose Store as a first-class Mosaic system application.
 * - 2026-08-29: expose app minimize/terminate and dock-hide context actions.
 * - 2026-08-29: expose native Files and Terminal system-app actions.
 * - 2026-08-28: initial dock surface and application-state indicators.
 */
#import <UIKit/UIKit.h>

#import "MosaicDesktopAppearance.h"
#import "MosaicLibrary.h"

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICDockApplicationState) {
    MOSAICDockApplicationStateIdle = 0,
    MOSAICDockApplicationStateRunning,
    MOSAICDockApplicationStateMinimized,
    MOSAICDockApplicationStateSuspended,
};

@class MosaicDesktopDockView;

@protocol MosaicDesktopDockViewDelegate <NSObject>
- (void)desktopDock:(MosaicDesktopDockView*)dock
   didActivateEntry:(MOSAICLibraryEntry*)entry;
- (void)desktopDockDidRequestLibrary:(MosaicDesktopDockView*)dock;
- (void)desktopDockDidRequestSettings:(MosaicDesktopDockView*)dock;
- (void)desktopDockDidRequestEdgeChange:(MosaicDesktopDockView*)dock;
@optional
- (void)desktopDockDidRequestFiles:(MosaicDesktopDockView*)dock;
- (void)desktopDockDidRequestTerminal:(MosaicDesktopDockView*)dock;
- (void)desktopDockDidRequestStore:(MosaicDesktopDockView*)dock;
- (void)desktopDockDidRequestSpaces:(MosaicDesktopDockView*)dock;
- (void)desktopDock:(MosaicDesktopDockView*)dock
 didRequestMinimizeEntry:(MOSAICLibraryEntry*)entry;
- (void)desktopDock:(MosaicDesktopDockView*)dock
 didRequestTerminateEntry:(MOSAICLibraryEntry*)entry;
- (void)desktopDockDidRequestHide:(MosaicDesktopDockView*)dock;
@end

/// Presentation-only application dock. It owns no process lifecycle state: the
/// desktop/session coordinator supplies application states and handles actions.
@interface MosaicDesktopDockView : UIView

@property(nonatomic, weak, nullable) id<MosaicDesktopDockViewDelegate> delegate;
@property(nonatomic, assign) MOSAICDockEdge edge;

- (void)reloadApplications;
- (void)setApplicationState:(MOSAICDockApplicationState)state
                 forEntryID:(NSString*)entryID;

@end

NS_ASSUME_NONNULL_END
