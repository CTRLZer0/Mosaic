/*
 * Mosaic — desktop experience controller.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: premium desktop UX orchestration above runtime/lifecycle ownership.
 * Changelog:
 * - 2026-08-29: expose scene-local focused guest changes for external controls.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicDesktopController.h"

NS_ASSUME_NONNULL_BEGIN

@class MosaicGuestConsoleController;

typedef void (^MosaicDesktopFocusedGuestHandler)(
    MosaicGuestConsoleController* _Nullable controller,
    NSString* _Nullable entryID);

/// Adds workspace-oriented UX (Mission Control, Spaces, snapping, command
/// palette, guest menus and presentation restore) without moving guest
/// lifecycle/runtime responsibilities out of MosaicDesktopController.
@interface MosaicDesktopExperienceController : MosaicDesktopController

/// Scene-local focus signal. External-display control surfaces subscribe to
/// the desktop instance they own instead of relying on a process-global
/// "last launched guest" pointer. Invoked on the main queue with nil when the
/// focused surface is Library/Desktop or the focused guest is minimized/dies.
@property(nonatomic, copy, nullable) MosaicDesktopFocusedGuestHandler focusedGuestDidChangeHandler;

@end

NS_ASSUME_NONNULL_END
