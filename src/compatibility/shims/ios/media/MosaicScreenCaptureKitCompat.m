/*
 * Mosaic — dedicated macOS compatibility provider.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <Foundation/Foundation.h>
#define MOSAIC_SCK_STUB_CLASS(name) @interface name : NSObject @end @implementation name @end
#define MOSAIC_SCK_STUB_CONSTANT(name) __attribute__((visibility("default"))) const void* name = NULL
MOSAIC_SCK_STUB_CLASS(SCContentFilter)
MOSAIC_SCK_STUB_CLASS(SCContentSharingPicker)
MOSAIC_SCK_STUB_CLASS(SCScreenshotManager)
MOSAIC_SCK_STUB_CLASS(SCShareableContent)
MOSAIC_SCK_STUB_CLASS(SCStream)
MOSAIC_SCK_STUB_CLASS(SCStreamConfiguration)
MOSAIC_SCK_STUB_CONSTANT(SCStreamFrameInfoBoundingRect);
MOSAIC_SCK_STUB_CONSTANT(SCStreamFrameInfoContentRect);
MOSAIC_SCK_STUB_CONSTANT(SCStreamFrameInfoContentScale);
MOSAIC_SCK_STUB_CONSTANT(SCStreamFrameInfoDirtyRects);
MOSAIC_SCK_STUB_CONSTANT(SCStreamFrameInfoPresenterOverlayContentRect);
MOSAIC_SCK_STUB_CONSTANT(SCStreamFrameInfoScaleFactor);
MOSAIC_SCK_STUB_CONSTANT(SCStreamFrameInfoStatus);
