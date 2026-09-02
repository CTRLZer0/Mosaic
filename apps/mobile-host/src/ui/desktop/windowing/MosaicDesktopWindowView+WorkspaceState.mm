/*
 * Mosaic — desktop window workspace state.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: associated presentation state kept outside reusable window chrome.
 * Changelog:
 * - 2026-08-28: initial implementation.
 */
#import "MosaicDesktopWindowView.h"

#import <objc/runtime.h>

static const void* kMosaicWorkspaceHiddenKey = &kMosaicWorkspaceHiddenKey;

@implementation MosaicDesktopWindowView (WorkspaceState)

- (BOOL)isWorkspaceHidden {
    return [objc_getAssociatedObject(self, kMosaicWorkspaceHiddenKey) boolValue];
}

- (void)setWorkspaceHidden:(BOOL)workspaceHidden {
    objc_setAssociatedObject(self, kMosaicWorkspaceHiddenKey, @(workspaceHidden),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

@end
