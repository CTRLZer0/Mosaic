/*
 * Mosaic — phone external-display controls.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

/// Phone-side companion UI for a Mosaic desktop shown on a connected display.
/// It never owns a guest lifecycle; it forwards launch requests to the external
/// desktop and normalized input to MosaicRemoteInputRouter.
@interface MosaicPhoneExternalControlController : UIViewController
@end

NS_ASSUME_NONNULL_END
