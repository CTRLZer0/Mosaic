/*
 * Mosaic — runner compatibility resource synchronizer.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: copy validated data-only compatibility resources from the active
 * runtime store into OS-isolated runner app groups.
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT void MOSAICSyncRunnerCompatibilityResources(void);
FOUNDATION_EXPORT void MOSAICSyncCompatibilityResourcesForAppGroup(NSString* appGroupIdentifier);

NS_ASSUME_NONNULL_END
