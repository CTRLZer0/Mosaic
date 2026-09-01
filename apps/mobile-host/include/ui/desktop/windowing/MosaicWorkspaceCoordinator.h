/*
 * Mosaic — desktop workspace coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Mission Control, Spaces, show-desktop and persistent window layout.
 * Changelog:
 * - 2026-08-29: expose targeted Space removal for dedicated fullscreen workspaces.
 * - 2026-08-29: persist a selectable, non-removable primary Space.
 * - 2026-08-28: initial implementation.
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

@class MosaicDesktopWindowView;

typedef NS_ENUM(NSInteger, MosaicWindowSnapZone) {
    MosaicWindowSnapZoneNone = 0,
    MosaicWindowSnapZoneLeft,
    MosaicWindowSnapZoneRight,
    MosaicWindowSnapZoneTopLeft,
    MosaicWindowSnapZoneTopRight,
    MosaicWindowSnapZoneBottomLeft,
    MosaicWindowSnapZoneBottomRight,
    MosaicWindowSnapZoneMaximize,
};

/// Presentation-only workspace manager. Runtime/process lifecycle remains owned
/// by the guest/session layer; this class only controls visibility, geometry,
/// Spaces membership and Mission Control presentation.
@interface MosaicWorkspaceCoordinator : NSObject

- (instancetype)initWithHostController:(UIViewController*)hostController;

@property(nonatomic, readonly) NSInteger currentSpaceIndex;
@property(nonatomic, readonly) NSInteger spaceCount;
/// Stable logical Space selected as the desktop's primary/home Space. It
/// defaults to the first Space and cannot itself be removed.
@property(nonatomic, readonly) NSInteger primarySpaceIndex;

/// Called whenever a window selected from Mission Control becomes active.
@property(nonatomic, copy, nullable) void (^focusWindowHandler)(MosaicDesktopWindowView* window);

- (void)presentMissionControl;
- (void)showDesktop;
- (void)selectSpaceAtIndex:(NSInteger)index;
- (void)cycleSpaceByOffset:(NSInteger)offset;
- (void)addSpace;
/// Inserts a Space immediately after `index` and leaves the current Space
/// unchanged. Fullscreen guests use this so the window can slide off to the
/// right without taking the user with it. Returns the new Space index, or -1
/// when the desktop is already at capacity.
- (NSInteger)insertSpaceAfterIndex:(NSInteger)index;
- (void)removeCurrentSpace;
/// Changes which Space is treated as the primary/home desktop. The selected
/// Space remains in place; this only changes its ownership designation.
- (void)setPrimarySpaceIndex:(NSInteger)index;
/// Removes an arbitrary Space without first exposing it. Windows assigned to
/// the removed Space are rehomed to the preferred destination, and all higher
/// indices are compacted. This is used to tear down dedicated fullscreen Spaces
/// even when their guest is terminated from another desktop.
- (void)removeSpaceAtIndex:(NSInteger)spaceIndex
 preferredDestinationIndex:(NSInteger)destinationIndex;
- (void)moveWindow:(MosaicDesktopWindowView*)window toSpaceIndex:(NSInteger)spaceIndex;
- (void)applyCurrentSpaceVisibility;

/// Computes a macOS-style snap target inside the caller-provided desktop work
/// area. Passing None returns CGRectNull.
- (CGRect)frameForSnapZone:(MosaicWindowSnapZone)zone inWorkArea:(CGRect)workArea;

/// Persist/restore presentation state only. Guest relaunch remains a separate
/// lifecycle concern and is intentionally not triggered from this coordinator.
- (void)persistWindowState;
- (void)restoreWindowStateForWindow:(MosaicDesktopWindowView*)window;

@end

NS_ASSUME_NONNULL_END
