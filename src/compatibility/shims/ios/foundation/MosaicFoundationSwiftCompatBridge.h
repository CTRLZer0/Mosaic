/*
 * Mosaic — Foundation Swift desktop bridge
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: C/Objective-C declarations required to recreate macOS-only Swift
 * Foundation value types without importing unavailable iOS headers.
 */

#import <Foundation/NSObject.h>
#import <CoreGraphics/CoreGraphics.h>

typedef struct {
    CGFloat m11, m12, m21, m22;
    CGFloat tX, tY;
} NSAffineTransformStruct;

@interface NSAffineTransform : NSObject
@property(nonatomic) NSAffineTransformStruct transformStruct;
@end

extern NSAffineTransform *MosaicFoundationCreateAffineTransform(
    CGFloat m11, CGFloat m12, CGFloat m21, CGFloat m22, CGFloat tX, CGFloat tY);
