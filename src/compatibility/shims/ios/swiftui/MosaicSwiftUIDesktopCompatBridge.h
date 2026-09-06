/*
 * Mosaic — Objective-C surface visible to the SwiftUI desktop ABI bridge.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * These are declarations only. The concrete NSResponder/NSView classes live in
 * MosaicAppKitCompat; keeping the Swift facade linked to that provider avoids a
 * second AppKit object hierarchy.
 */
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>

NS_ASSUME_NONNULL_BEGIN
@interface NSResponder : NSObject
@end

@interface NSView : NSResponder
- (instancetype)init;
- (instancetype)initWithFrame:(CGRect)frame;
@end

@interface NSViewController : NSResponder
- (instancetype)init;
@end
NS_ASSUME_NONNULL_END
