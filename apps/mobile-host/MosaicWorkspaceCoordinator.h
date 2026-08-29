/*
 * Mosaic — desktop workspace coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Mission Control, Spaces, show-desktop and persistent window layout.
 * Changelog:
 * - 2026-08-29: expose targeted Space removal for dedicated fullscreen workspaces.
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

/// Called whenever a window selected from Mission Control becomes active.
@property(nonatomic, copy, nullable) void (^focusWindowHandler)(MosaicDesktopWindowView* window);

- (void)presentMissionControl;
- (void)showDesktop;
- (void)cycleSpaceByOffset:(NSInteger)offset;
- (void)addSpace;
- (void)removeCurrentSpace;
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
