/*
 * Mosaic — declarations for the Swift AppKit overlay compatibility layer.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * These C shapes mirror the public macOS SDK ABI used by the Swift overlay.
 * Runtime AppKit classes/functions remain implemented by MosaicAppKitCompat.
 */
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>

typedef CGFloat NSFontWeight NS_TYPED_EXTENSIBLE_ENUM;
typedef float NSLayoutPriority NS_TYPED_EXTENSIBLE_ENUM;
typedef float NSStackViewVisibilityPriority NS_TYPED_EXTENSIBLE_ENUM;
typedef NS_ENUM(NSInteger, NSCompositingOperation) {
    NSCompositingOperationClear = 0,
    NSCompositingOperationCopy = 1,
    NSCompositingOperationSourceOver = 2,
};

@class UIImage;
@interface NSColor : NSObject
- (instancetype)initWithMosaicRed:(CGFloat)red
                            green:(CGFloat)green
                             blue:(CGFloat)blue
                            alpha:(CGFloat)alpha;
@end

@interface NSImage : NSObject
- (instancetype)initWithMosaicUIImage:(UIImage *)image;
@end

@interface NSMenuItem : NSObject
+ (instancetype)sectionHeaderWithTitle:(NSString *)title;
@end

@interface NSSound : NSObject
@end

// Swift-only overlay declarations need the same Objective-C runtime identity
// as MosaicAppKitCompat. Keep this bridge intentionally minimal: the concrete
// NSEvent implementation and full private contract remain in AppKitCompat.
@interface NSEvent : NSObject
@property(nonatomic, copy) NSString* charactersIgnoringModifiers;
@end

FOUNDATION_EXPORT void NSBeep(void);
