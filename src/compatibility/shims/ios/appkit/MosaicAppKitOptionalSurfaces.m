/*
 * Mosaic — AppKit optional surfaces
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: optional AppKit classes used by desktop frameworks and Qt plugins.
 * Changelog:
 * - 2026-08-28 — extract optional classes from the AppKit compatibility facade.
 * - 2026-08-28 — implement the color-space ABI required by Qt Cocoa palettes.
 * - 2026-08-28 — add view and graphics-context identities used by Qt styles.
 * - 2026-08-28 — add the cell hierarchy required by the macOS Qt style plugin.
 * - 2026-08-28 — add the combo-box identity required by the macOS Qt style plugin.
 * - 2026-08-28 — add the progress-indicator identity required by the macOS Qt style plugin.
 * - 2026-08-28 — add the slider identity required by the macOS Qt style plugin.
 * - 2026-08-28 — add the split-view identity required by the macOS Qt style plugin.
 * - 2026-08-28 — add the stepper-cell identity required by the macOS Qt style plugin.
 */

#import "MosaicAppKitCompatPrivate.h"
#import <CoreGraphics/CoreGraphics.h>
#import <objc/message.h>

#include <math.h>

static char kTrackingAreaRectKey;
static char kTrackingAreaOptionsKey;
static char kTrackingAreaOwnerKey;
static char kTrackingAreaUserInfoKey;

// AppKit's NSEdgeInsets and UIKit's UIEdgeInsets have the same four-CGFloat
// ABI. Keep this shim independent from UIKit so its AppKit class stubs do not
// collide with UIKit declarations such as NSShadow.
typedef struct {
    CGFloat top;
    CGFloat left;
    CGFloat bottom;
    CGFloat right;
} MosaicEdgeInsets;

@interface NSResponder : MOSAICAppKitStub
@end

@interface NSView : NSResponder
- (instancetype)initWithFrame:(CGRect)frame;
- (void)insertText:(id)string replacementRange:(NSRange)replacementRange;
@end

@interface NSWindow : NSResponder
- (instancetype)initWithContentRect:(CGRect)contentRect
                          styleMask:(NSUInteger)styleMask
                            backing:(NSUInteger)backingType
                              defer:(BOOL)defer;
- (void)orderFrontRegardless;
@end

// Desktop classes referenced by Chromium outside the initial Mosaic window
// subset. Keep their Objective-C identity valid so class refs bind cleanly;
// feature-specific methods can be promoted from the fallback base as the
// corresponding iOS bridge is implemented.
#define MOSAIC_APPKIT_STUB(name) \
    @interface name : MOSAICAppKitStub @end \
    @implementation name @end

#define MOSAIC_APPKIT_VIEW_STUB(name) \
    @interface name : NSView @end \
    @implementation name @end

MOSAIC_APPKIT_STUB(NSAccessibilityCustomAction)
MOSAIC_APPKIT_STUB(NSAccessibilityElement)
MOSAIC_APPKIT_STUB(NSAccessibilityRemoteUIElement)
MOSAIC_APPKIT_STUB(NSAlert)
MOSAIC_APPKIT_STUB(NSAnimation)
MOSAIC_APPKIT_STUB(NSAnimationContext)
@interface NSAppearance : MOSAICAppKitStub {
    NSString* _name;
}
+ (instancetype)appearanceNamed:(NSAppearanceName)name;
+ (instancetype)currentAppearance;
+ (void)setCurrentAppearance:(NSAppearance*)appearance;
- (NSString*)name;
- (NSString*)bestMatchFromAppearancesWithNames:(NSArray<NSAppearanceName>*)names;
- (BOOL)allowsVibrancy;
@end

@implementation NSAppearance
+ (instancetype)appearanceNamed:(NSAppearanceName)name {
    NSAppearance* appearance = [[self alloc] init];
    appearance->_name = [name copy] ?: NSAppearanceNameAqua;
    return appearance;
}

+ (instancetype)currentAppearance {
    static NSAppearance* appearance;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        appearance = [self appearanceNamed:NSAppearanceNameAqua];
    });
    return appearance;
}

+ (void)setCurrentAppearance:(NSAppearance*)appearance {
    (void)appearance;
}

- (NSString*)name { return _name ?: NSAppearanceNameAqua; }

- (NSString*)bestMatchFromAppearancesWithNames:(NSArray<NSAppearanceName>*)names {
    if (names.count == 0) return nil;
    for (NSString* candidate in names) {
        if ([candidate isEqualToString:self.name]) return candidate;
    }
    return names.firstObject;
}

- (BOOL)allowsVibrancy { return NO; }
@end

MOSAIC_APPKIT_STUB(NSBezierPath)
MOSAIC_APPKIT_STUB(NSBitmapImageRep)
MOSAIC_APPKIT_STUB(NSCandidateListTouchBarItem)

typedef NSInteger NSColorSpaceModel;
enum {
    NSColorSpaceModelGray = 0,
    NSColorSpaceModelRGB = 1,
    NSColorSpaceModelCMYK = 2,
};

// Qt compares NSColor's colorSpace object by identity before reading its
// components.  A real, stable color-space object is therefore required here;
// forwarding genericRGBColorSpace to the zero-return fallback makes Qt take a
// less constrained path and leaves it with an invalid AppKit contract.
@interface NSColorSpace : MOSAICAppKitStub {
    NSString* _name;
    NSColorSpaceModel _model;
    NSUInteger _numberOfComponents;
    CGColorSpaceRef _cgColorSpace;
}
+ (instancetype)spaceWithName:(NSString*)name
                         model:(NSColorSpaceModel)model
              numberOfComponents:(NSUInteger)numberOfComponents;
+ (instancetype)genericRGBColorSpace;
+ (instancetype)deviceRGBColorSpace;
+ (instancetype)genericCMYKColorSpace;
+ (instancetype)deviceCMYKColorSpace;
- (NSUInteger)numberOfComponents;
- (NSUInteger)numberOfColorComponents;
- (NSColorSpaceModel)colorSpaceModel;
- (NSString*)colorSpaceName;
- (CGColorSpaceRef)CGColorSpace;
- (NSData*)ICCProfileData;
@end

@implementation NSColorSpace
+ (instancetype)spaceWithName:(NSString*)name
                         model:(NSColorSpaceModel)model
              numberOfComponents:(NSUInteger)numberOfComponents {
    NSColorSpace* space = [[self alloc] init];
    space->_name = [name copy];
    space->_model = model;
    space->_numberOfComponents = numberOfComponents;
    if (model == NSColorSpaceModelCMYK) {
        space->_cgColorSpace = CGColorSpaceCreateDeviceCMYK();
    } else {
        // Device color spaces on iOS intentionally have no ICC payload. Qt's
        // QCocoaScreen asks for ICCProfileData during screen enumeration, so
        // use the named sRGB space when available to provide a parseable
        // profile while retaining the device-RGB fallback for older systems.
        space->_cgColorSpace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (space->_cgColorSpace == NULL) {
            space->_cgColorSpace = CGColorSpaceCreateDeviceRGB();
        }
    }
    return space;
}

+ (instancetype)genericRGBColorSpace {
    static NSColorSpace* space;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        space = [self spaceWithName:NSGenericRGBColorSpace
                              model:NSColorSpaceModelRGB
                   numberOfComponents:4];
    });
    return space;
}

+ (instancetype)deviceRGBColorSpace {
    return [self genericRGBColorSpace];
}

+ (instancetype)genericCMYKColorSpace {
    static NSColorSpace* space;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        space = [self spaceWithName:NSGenericCMYKColorSpace
                              model:NSColorSpaceModelCMYK
                   numberOfComponents:5];
    });
    return space;
}

+ (instancetype)deviceCMYKColorSpace {
    return [self genericCMYKColorSpace];
}

- (NSUInteger)numberOfComponents { return _numberOfComponents; }
- (NSUInteger)numberOfColorComponents {
    return _numberOfComponents > 0 ? _numberOfComponents - 1 : 0;
}
- (NSColorSpaceModel)colorSpaceModel { return _model; }
- (NSString*)colorSpaceName { return _name; }
- (CGColorSpaceRef)CGColorSpace { return _cgColorSpace; }
- (NSData*)ICCProfileData {
    if (_cgColorSpace == NULL) {
        return nil;
    }
    return CFBridgingRelease(CGColorSpaceCopyICCData(_cgColorSpace));
}
@end

// Qt's Cocoa theme queries these colors while the platform plugin is being
// constructed. Returning real color objects keeps that initialization path
// valid on iOS and gives later CGColor queries a stable value.
@interface NSColor : MOSAICAppKitStub {
    CGFloat _red;
    CGFloat _green;
    CGFloat _blue;
    CGFloat _alpha;
}
+ (instancetype)colorWithCalibratedRed:(CGFloat)red
                                  green:(CGFloat)green
                                   blue:(CGFloat)blue
                                  alpha:(CGFloat)alpha;
+ (instancetype)colorWithDeviceCyan:(CGFloat)cyan
                              magenta:(CGFloat)magenta
                               yellow:(CGFloat)yellow
                                black:(CGFloat)black
                                alpha:(CGFloat)alpha;
+ (instancetype)clearColor;
+ (instancetype)whiteColor;
+ (instancetype)blackColor;
+ (instancetype)redColor;
+ (instancetype)greenColor;
+ (instancetype)blueColor;
+ (instancetype)yellowColor;
+ (instancetype)orangeColor;
+ (instancetype)purpleColor;
+ (instancetype)brownColor;
+ (instancetype)cyanColor;
+ (instancetype)magentaColor;
+ (instancetype)grayColor;
+ (instancetype)lightGrayColor;
+ (instancetype)darkGrayColor;
+ (instancetype)controlTextColor;
+ (instancetype)disabledControlTextColor;
+ (instancetype)headerTextColor;
+ (instancetype)textColor;
+ (instancetype)labelColor;
+ (instancetype)secondaryLabelColor;
+ (instancetype)windowBackgroundColor;
+ (instancetype)controlColor;
+ (instancetype)controlBackgroundColor;
+ (instancetype)selectedControlColor;
+ (instancetype)selectedControlTextColor;
+ (instancetype)textBackgroundColor;
+ (instancetype)unemphasizedSelectedContentBackgroundColor;
+ (instancetype)linkColor;
+ (instancetype)placeholderTextColor;
+ (instancetype)controlAccentColor;
+ (instancetype)unemphasizedSelectedTextColor;
+ (instancetype)selectedMenuItemTextColor;
+ (NSArray*)alternatingContentBackgroundColors;
+ (instancetype)selectedContentBackgroundColor;
+ (instancetype)alternateSelectedControlTextColor;
+ (instancetype)keyboardFocusIndicatorColor;
+ (instancetype)gridColor;
+ (instancetype)separatorColor;
+ (instancetype)shadowColor;
- (CGFloat)redComponent;
- (CGFloat)greenComponent;
- (CGFloat)blueComponent;
- (CGFloat)alphaComponent;
- (NSInteger)type;
- (NSColorSpaceModel)colorSpaceModel;
- (NSColorSpace*)colorSpace;
- (NSUInteger)numberOfComponents;
- (void)getComponents:(CGFloat*)components;
- (CGColorRef)CGColor;
- (instancetype)colorUsingType:(NSInteger)type;
- (instancetype)blendedColorWithFraction:(CGFloat)fraction ofColor:(NSColor*)color;
- (instancetype)highlightWithLevel:(CGFloat)level;
- (instancetype)shadowWithLevel:(CGFloat)level;
- (void)set;
- (void)setFill;
- (void)setStroke;
@end

@implementation NSColor

// AppKit's semantic color factories return objects whose lifetime is managed
// by the caller.  Some Qt palette paths retain only the converted QColor and
// keep the original NSColor pointer across an appearance notification.  The
// iOS bridge has no native NSColor catalog to own those objects, so keep every
// bridge-created color alive for the lifetime of the guest.  This also makes
// the compatibility object safe when a queued CoreFoundation notification
// revisits a palette after the creating autorelease pool has drained.
static NSMutableArray* MosaicColorKeepAlive;
static NSObject* MosaicColorKeepAliveLock;

static void MosaicKeepColorAlive(NSColor* color) {
    if (color == nil) {
        return;
    }
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        MosaicColorKeepAliveLock = [NSObject new];
        MosaicColorKeepAlive = [NSMutableArray array];
    });
    @synchronized (MosaicColorKeepAliveLock) {
        [MosaicColorKeepAlive addObject:color];
    }
}

+ (instancetype)colorWithCalibratedRed:(CGFloat)red
                                  green:(CGFloat)green
                                   blue:(CGFloat)blue
                                  alpha:(CGFloat)alpha {
    NSColor* color = [[self alloc] init];
    color->_red = fmax(0.0, fmin(1.0, red));
    color->_green = fmax(0.0, fmin(1.0, green));
    color->_blue = fmax(0.0, fmin(1.0, blue));
    color->_alpha = fmax(0.0, fmin(1.0, alpha));
    MosaicKeepColorAlive(color);
    return color;
}

+ (instancetype)colorWithSRGBRed:(CGFloat)red
                             green:(CGFloat)green
                              blue:(CGFloat)blue
                             alpha:(CGFloat)alpha {
    return [self colorWithCalibratedRed:red green:green blue:blue alpha:alpha];
}

+ (instancetype)colorWithDeviceRed:(CGFloat)red
                               green:(CGFloat)green
                                blue:(CGFloat)blue
                               alpha:(CGFloat)alpha {
    return [self colorWithCalibratedRed:red green:green blue:blue alpha:alpha];
}

+ (instancetype)colorWithCalibratedWhite:(CGFloat)white alpha:(CGFloat)alpha {
    return [self colorWithCalibratedRed:white green:white blue:white alpha:alpha];
}

+ (instancetype)colorWithDeviceWhite:(CGFloat)white alpha:(CGFloat)alpha {
    return [self colorWithCalibratedWhite:white alpha:alpha];
}

+ (instancetype)colorWithDeviceCyan:(CGFloat)cyan
                              magenta:(CGFloat)magenta
                               yellow:(CGFloat)yellow
                                black:(CGFloat)black
                                alpha:(CGFloat)alpha {
    return [self colorWithCalibratedRed:(1.0 - fmin(1.0, cyan)) * (1.0 - fmin(1.0, black))
                                   green:(1.0 - fmin(1.0, magenta)) * (1.0 - fmin(1.0, black))
                                    blue:(1.0 - fmin(1.0, yellow)) * (1.0 - fmin(1.0, black))
                                   alpha:alpha];
}

+ (instancetype)clearColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0]; }
+ (instancetype)whiteColor { return [self colorWithCalibratedRed:1 green:1 blue:1 alpha:1]; }
+ (instancetype)blackColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:1]; }
+ (instancetype)redColor { return [self colorWithCalibratedRed:1 green:0 blue:0 alpha:1]; }
+ (instancetype)greenColor { return [self colorWithCalibratedRed:0 green:1 blue:0 alpha:1]; }
+ (instancetype)blueColor { return [self colorWithCalibratedRed:0 green:0 blue:1 alpha:1]; }
+ (instancetype)yellowColor { return [self colorWithCalibratedRed:1 green:1 blue:0 alpha:1]; }
+ (instancetype)orangeColor { return [self colorWithCalibratedRed:1 green:0.5 blue:0 alpha:1]; }
+ (instancetype)purpleColor { return [self colorWithCalibratedRed:0.5 green:0 blue:0.5 alpha:1]; }
+ (instancetype)brownColor { return [self colorWithCalibratedRed:0.6 green:0.4 blue:0.2 alpha:1]; }
+ (instancetype)cyanColor { return [self colorWithCalibratedRed:0 green:1 blue:1 alpha:1]; }
+ (instancetype)magentaColor { return [self colorWithCalibratedRed:1 green:0 blue:1 alpha:1]; }
+ (instancetype)grayColor { return [self colorWithCalibratedRed:0.5 green:0.5 blue:0.5 alpha:1]; }
+ (instancetype)lightGrayColor { return [self colorWithCalibratedRed:0.75 green:0.75 blue:0.75 alpha:1]; }
+ (instancetype)darkGrayColor { return [self colorWithCalibratedRed:0.25 green:0.25 blue:0.25 alpha:1]; }
+ (instancetype)controlTextColor { return [self blackColor]; }
+ (instancetype)disabledControlTextColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0.5]; }
+ (instancetype)headerTextColor { return [self blackColor]; }
+ (instancetype)textColor { return [self blackColor]; }
+ (instancetype)labelColor { return [self blackColor]; }
+ (instancetype)secondaryLabelColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0.55]; }
+ (instancetype)windowBackgroundColor { return [self whiteColor]; }
+ (instancetype)controlColor { return [self colorWithCalibratedRed:0.93 green:0.93 blue:0.93 alpha:1]; }
+ (instancetype)controlBackgroundColor { return [self controlColor]; }
+ (instancetype)selectedControlColor { return [self colorWithCalibratedRed:0.25 green:0.5 blue:0.95 alpha:1]; }
+ (instancetype)selectedControlTextColor { return [self whiteColor]; }
+ (instancetype)textBackgroundColor { return [self whiteColor]; }
+ (instancetype)unemphasizedSelectedContentBackgroundColor {
    return [self colorWithCalibratedRed:0.82 green:0.86 blue:0.94 alpha:1];
}
+ (instancetype)linkColor { return [self colorWithCalibratedRed:0.06 green:0.32 blue:0.82 alpha:1]; }
+ (instancetype)placeholderTextColor {
    return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0.35];
}
+ (instancetype)controlAccentColor { return [self selectedControlColor]; }
+ (instancetype)unemphasizedSelectedTextColor { return [self blackColor]; }
+ (instancetype)selectedMenuItemTextColor { return [self whiteColor]; }
+ (NSArray*)alternatingContentBackgroundColors {
    return @[[self whiteColor],
             [self colorWithCalibratedRed:0.96 green:0.96 blue:0.96 alpha:1]];
}
+ (instancetype)selectedContentBackgroundColor { return [self selectedControlColor]; }
+ (instancetype)alternateSelectedControlTextColor { return [self whiteColor]; }
+ (instancetype)keyboardFocusIndicatorColor { return [self selectedControlColor]; }
+ (instancetype)gridColor { return [self colorWithCalibratedRed:0.8 green:0.8 blue:0.8 alpha:1]; }
+ (instancetype)separatorColor { return [self colorWithCalibratedRed:0.8 green:0.8 blue:0.8 alpha:1]; }
+ (instancetype)shadowColor { return [self colorWithCalibratedRed:0 green:0 blue:0 alpha:0.5]; }

- (CGFloat)redComponent { return _red; }
- (CGFloat)greenComponent { return _green; }
- (CGFloat)blueComponent { return _blue; }
- (CGFloat)alphaComponent { return _alpha; }
- (NSInteger)type { return 0; }
- (NSColorSpaceModel)colorSpaceModel { return NSColorSpaceModelRGB; }
- (NSColorSpace*)colorSpace { return [NSColorSpace genericRGBColorSpace]; }
- (NSUInteger)numberOfComponents { return 4; }
- (void)getComponents:(CGFloat*)components {
    if (components == NULL) return;
    components[0] = _red;
    components[1] = _green;
    components[2] = _blue;
    components[3] = _alpha;
}
- (NSString*)colorSpaceName { return NSGenericRGBColorSpace; }
- (void)getRed:(CGFloat*)red green:(CGFloat*)green blue:(CGFloat*)blue alpha:(CGFloat*)alpha {
    if (red != NULL) *red = _red;
    if (green != NULL) *green = _green;
    if (blue != NULL) *blue = _blue;
    if (alpha != NULL) *alpha = _alpha;
}
- (void)getWhite:(CGFloat*)white alpha:(CGFloat*)alpha {
    if (white != NULL) *white = (_red + _green + _blue) / 3.0;
    if (alpha != NULL) *alpha = _alpha;
}
- (CGColorRef)CGColor {
    return CGColorCreateGenericRGB(_red, _green, _blue, _alpha);
}
- (instancetype)colorUsingType:(NSInteger)type {
    (void)type;
    return self;
}
- (instancetype)colorUsingColorSpaceName:(NSColorSpaceName)colorSpaceName {
    (void)colorSpaceName;
    return self;
}
- (instancetype)colorUsingColorSpace:(id)colorSpace {
    (void)colorSpace;
    return self;
}
- (instancetype)blendedColorWithFraction:(CGFloat)fraction ofColor:(NSColor*)color {
    if (color == nil) return self;
    CGFloat amount = fmax(0.0, fmin(1.0, fraction));
    return [[self class] colorWithCalibratedRed:_red + (color->_red - _red) * amount
                                           green:_green + (color->_green - _green) * amount
                                            blue:_blue + (color->_blue - _blue) * amount
                                           alpha:_alpha + (color->_alpha - _alpha) * amount];
}
- (instancetype)highlightWithLevel:(CGFloat)level {
    return [self blendedColorWithFraction:fmax(0.0, fmin(1.0, level)) ofColor:[NSColor whiteColor]];
}
- (instancetype)shadowWithLevel:(CGFloat)level {
    return [self blendedColorWithFraction:fmax(0.0, fmin(1.0, level)) ofColor:[NSColor blackColor]];
}
- (void)set {}
- (void)setFill {}
- (void)setStroke {}
@end
MOSAIC_APPKIT_STUB(NSColorSampler)
MOSAIC_APPKIT_VIEW_STUB(NSControl)
@interface NSCursor : MOSAICAppKitStub
+ (instancetype)arrowCursor;
+ (instancetype)currentCursor;
- (void)set;
- (void)push;
- (void)pop;
@end

@implementation NSCursor
+ (instancetype)arrowCursor {
    return [[self alloc] init];
}

+ (instancetype)currentCursor {
    static NSCursor* cursor;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        cursor = [[self alloc] init];
    });
    return cursor;
}

- (void)set {}
- (void)push {}
- (void)pop {}
@end

MOSAIC_APPKIT_STUB(NSCustomTouchBarItem)
MOSAIC_APPKIT_STUB(NSDraggingItem)
MOSAIC_APPKIT_STUB(NSFont)
MOSAIC_APPKIT_STUB(NSFontDescriptor)
MOSAIC_APPKIT_STUB(NSFontManager)
MOSAIC_APPKIT_VIEW_STUB(NSGlassEffectView)
MOSAIC_APPKIT_STUB(NSGraphicsContext)
MOSAIC_APPKIT_STUB(NSGroupTouchBarItem)

// Qt's macOS image category is linked into FreeCAD's QtGui dylib. These
// methods preserve its symbol-image path without requiring AppKit itself;
// the UI bridge does not render SF Symbols, but returning a valid NSImage
// keeps the optional decoration path non-fatal.
@interface NSImage : MOSAICAppKitStub
+ (instancetype)imageWithSystemSymbolName:(NSString*)name
                    accessibilityDescription:(NSString*)description;
+ (instancetype)imageWithSize:(CGSize)size
                       flipped:(BOOL)flipped
                drawingHandler:(id)handler;
- (instancetype)imageWithSymbolConfiguration:(id)configuration;
@end

@implementation NSImage
+ (instancetype)imageWithSystemSymbolName:(NSString*)name
                    accessibilityDescription:(NSString*)description {
    (void)name;
    (void)description;
    return [[self alloc] init];
}

+ (instancetype)imageWithSize:(CGSize)size
                       flipped:(BOOL)flipped
                drawingHandler:(id)handler {
    (void)size;
    (void)flipped;
    (void)handler;
    return [[self alloc] init];
}

- (instancetype)imageWithSymbolConfiguration:(id)configuration {
    (void)configuration;
    return self;
}
@end

@interface NSImageSymbolConfiguration : MOSAICAppKitStub
+ (instancetype)configurationWithPointSize:(CGFloat)pointSize
                                     weight:(CGFloat)weight
                                      scale:(NSInteger)scale;
+ (instancetype)configurationWithHierarchicalColor:(id)color;
+ (instancetype)configurationWithPaletteColors:(NSArray*)colors;
+ (instancetype)configurationWithTintColor:(id)color;
- (instancetype)configurationByApplyingConfiguration:(NSImageSymbolConfiguration*)configuration;
@end

@implementation NSImageSymbolConfiguration
+ (instancetype)configurationWithPointSize:(CGFloat)pointSize
                                     weight:(CGFloat)weight
                                      scale:(NSInteger)scale {
    (void)pointSize;
    (void)weight;
    (void)scale;
    return [[self alloc] init];
}

+ (instancetype)configurationWithHierarchicalColor:(id)color {
    (void)color;
    return [[self alloc] init];
}

+ (instancetype)configurationWithPaletteColors:(NSArray*)colors {
    (void)colors;
    return [[self alloc] init];
}

+ (instancetype)configurationWithTintColor:(id)color {
    (void)color;
    return [[self alloc] init];
}

- (instancetype)configurationByApplyingConfiguration:(NSImageSymbolConfiguration*)configuration {
    (void)configuration;
    return self;
}
@end

MOSAIC_APPKIT_VIEW_STUB(NSImageView)
MOSAIC_APPKIT_VIEW_STUB(NSBox)
MOSAIC_APPKIT_VIEW_STUB(NSComboBox)
MOSAIC_APPKIT_VIEW_STUB(NSProgressIndicator)
MOSAIC_APPKIT_VIEW_STUB(NSSlider)
MOSAIC_APPKIT_VIEW_STUB(NSSplitView)
MOSAIC_APPKIT_STUB(NSCell)
@interface NSButtonCell : NSCell @end
@implementation NSButtonCell @end
@interface NSStepperCell : NSCell @end
@implementation NSStepperCell @end
MOSAIC_APPKIT_STUB(NSMenu)
MOSAIC_APPKIT_STUB(NSMenuItem)
MOSAIC_APPKIT_STUB(NSNextStepFrame)
MOSAIC_APPKIT_STUB(NSOpenPanel)
MOSAIC_APPKIT_STUB(NSPasteboard)
MOSAIC_APPKIT_STUB(NSPasteboardItem)
@interface NSPopUpButton : NSControl @end
@implementation NSPopUpButton @end
MOSAIC_APPKIT_STUB(NSPopUpButtonCell)
MOSAIC_APPKIT_STUB(NSPopover)
MOSAIC_APPKIT_STUB(NSPreviewRepresentingActivityItem)
MOSAIC_APPKIT_STUB(NSPageLayout)
MOSAIC_APPKIT_STUB(NSPrintInfo)
MOSAIC_APPKIT_STUB(NSPrintPanel)
MOSAIC_APPKIT_STUB(NSRunningApplication)
MOSAIC_APPKIT_STUB(NSSavePanel)

// Qt's Cocoa platform creates QScreen objects from NSScreen rather than from
// CoreGraphics alone. Returning a real, internally consistent screen keeps
// display enumeration useful on iOS while leaving rendering ownership with
// the host surface bridge.
@interface NSScreen : MOSAICAppKitStub
@property(nonatomic, readonly) CGRect frame;
@property(nonatomic, readonly) CGRect visibleFrame;
@property(nonatomic, readonly) CGFloat backingScaleFactor;
@property(nonatomic, readonly) NSInteger depth;
@property(nonatomic, readonly, copy) NSDictionary* deviceDescription;
@property(nonatomic, readonly, copy) NSString* localizedName;
@property(nonatomic, readonly, strong) id colorSpace;
- (MosaicEdgeInsets)safeAreaInsets;
+ (NSArray<NSScreen*>*)screens;
+ (NSScreen*)mainScreen;
@end

@implementation NSScreen {
    CGRect _frame;
    CGRect _visibleFrame;
    CGFloat _backingScaleFactor;
    NSInteger _depth;
    NSDictionary* _deviceDescription;
    NSString* _localizedName;
    id _colorSpace;
}

+ (NSArray<NSScreen*>*)screens {
    static NSArray<NSScreen*>* screens;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        screens = @[[[self alloc] init]];
    });
    return screens;
}

+ (NSScreen*)mainScreen {
    return [self screens].firstObject;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        // Keep UIKit out of this shim's compile-time surface: UIKit declares
        // several Foundation classes that AppKit guests also bind by name.
        // Resolve only the two screen properties needed by Qt at runtime.
        Class screenClass = NSClassFromString(@"UIScreen");
        id mainScreen = screenClass != Nil
            ? ((id (*)(id, SEL))objc_msgSend)(screenClass, sel_registerName("mainScreen"))
            : nil;
        CGRect bounds = mainScreen != nil
            ? ((CGRect (*)(id, SEL))objc_msgSend)(mainScreen, sel_registerName("bounds"))
            : CGRectZero;
        if (bounds.size.width <= 0 || bounds.size.height <= 0) {
            bounds = CGRectMake(0, 0, 1194, 834);
        }
        CGFloat scale = mainScreen != nil
            ? ((CGFloat (*)(id, SEL))objc_msgSend)(mainScreen, sel_registerName("nativeScale"))
            : 1.0;
        _frame = bounds;
        _visibleFrame = bounds;
        _backingScaleFactor = scale > 0 ? scale : 1.0;
        _depth = 32;
        _localizedName = @"Mosaic Display";
        _colorSpace = [NSColorSpace genericRGBColorSpace];
        _deviceDescription = @{
            @"NSScreenNumber": @((NSUInteger)1),
            @"NSDeviceColorSpaceName": @"NSDeviceRGBColorSpace",
        };
    }
    return self;
}
- (MosaicEdgeInsets)safeAreaInsets { return (MosaicEdgeInsets){0, 0, 0, 0}; }
@end

MOSAIC_APPKIT_STUB(NSScroller)
MOSAIC_APPKIT_STUB(NSShadow)
MOSAIC_APPKIT_STUB(NSSharingService)
MOSAIC_APPKIT_STUB(NSSharingServicePicker)
MOSAIC_APPKIT_STUB(NSSpeechSynthesizer)
MOSAIC_APPKIT_STUB(NSSpellChecker)
MOSAIC_APPKIT_STUB(NSStatusBar)
MOSAIC_APPKIT_STUB(NSStatusBarButton)
MOSAIC_APPKIT_STUB(NSTextInputContext)
MOSAIC_APPKIT_STUB(NSThemeFrame)
MOSAIC_APPKIT_STUB(NSTitlebarAccessoryViewController)
MOSAIC_APPKIT_STUB(NSToolbar)
MOSAIC_APPKIT_STUB(NSTouchBar)
@interface NSTrackingArea : MOSAICAppKitStub
- (instancetype)initWithRect:(CGRect)rect
                      options:(NSUInteger)options
                        owner:(id)owner
                     userInfo:(id)userInfo;
- (CGRect)rect;
- (NSUInteger)options;
- (id)owner;
- (id)userInfo;
@end

@implementation NSTrackingArea
- (instancetype)initWithRect:(CGRect)rect
                      options:(NSUInteger)options
                        owner:(id)owner
                     userInfo:(id)userInfo {
    self = [super init];
    if (self != nil) {
        NSValue* rectValue = [NSValue value:&rect withObjCType:@encode(CGRect)];
        objc_setAssociatedObject(self, &kTrackingAreaRectKey,
                                 rectValue,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        objc_setAssociatedObject(self, &kTrackingAreaOptionsKey, @(options),
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        objc_setAssociatedObject(self, &kTrackingAreaOwnerKey, owner,
                                 OBJC_ASSOCIATION_ASSIGN);
        objc_setAssociatedObject(self, &kTrackingAreaUserInfoKey, userInfo,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return self;
}

- (CGRect)rect {
    NSValue* value = objc_getAssociatedObject(self, &kTrackingAreaRectKey);
    CGRect rect = CGRectZero;
    if (value != nil) {
        [value getValue:&rect];
    }
    return rect;
}

- (NSUInteger)options {
    NSNumber* value = objc_getAssociatedObject(self, &kTrackingAreaOptionsKey);
    return value != nil ? value.unsignedIntegerValue : 0;
}

- (id)owner {
    return objc_getAssociatedObject(self, &kTrackingAreaOwnerKey);
}

- (id)userInfo {
    return objc_getAssociatedObject(self, &kTrackingAreaUserInfoKey);
}
@end

@interface NSViewController : NSResponder @end
@implementation NSViewController @end
MOSAIC_APPKIT_VIEW_STUB(NSVisualEffectView)
MOSAIC_APPKIT_STUB(NSWorkspace)
MOSAIC_APPKIT_STUB(NSWorkspaceOpenConfiguration)

// Qt PrintSupport and text services reference these AppKit subclasses during
// platform setup. They are intentionally lightweight, but retain the class
// hierarchy and singleton contracts expected by desktop callers.
@interface NSPanel : NSWindow
@property(nonatomic, assign, getter=isFloatingPanel) BOOL floatingPanel;
@property(nonatomic, assign) BOOL becomesKeyOnlyIfNeeded;
@property(nonatomic, assign) BOOL worksWhenModal;
@end

@implementation NSPanel
- (void)orderFrontRegardless {
    [super orderFrontRegardless];
}
@end

@interface NSColorPanel : NSPanel
+ (instancetype)sharedColorPanel;
@end

@implementation NSColorPanel
+ (instancetype)sharedColorPanel {
    static NSColorPanel* panel;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        panel = [[self alloc] initWithContentRect:CGRectZero
                                        styleMask:0
                                          backing:0
                                            defer:NO];
    });
    return panel;
}
@end

@interface NSFontPanel : NSPanel
+ (instancetype)sharedFontPanel;
@end

@implementation NSFontPanel
+ (instancetype)sharedFontPanel {
    static NSFontPanel* panel;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        panel = [[self alloc] initWithContentRect:CGRectZero
                                        styleMask:0
                                          backing:0
                                            defer:NO];
    });
    return panel;
}
@end

@interface NSTextView : NSView
@property(nonatomic, copy) NSString* string;
@property(nonatomic, assign, getter=isEditable) BOOL editable;
@property(nonatomic, assign, getter=isSelectable) BOOL selectable;
- (void)setString:(NSString*)string;
@end

@implementation NSTextView
- (instancetype)initWithFrame:(CGRect)frame {
    self = [super initWithFrame:frame];
    if (self) {
        _editable = YES;
        _selectable = YES;
        _string = @"";
    }
    return self;
}

- (void)setString:(NSString*)string {
    _string = [string copy] ?: @"";
}

- (void)insertText:(id)string replacementRange:(NSRange)replacementRange {
    (void)replacementRange;
    if (!self.editable || string == nil) {
        return;
    }
    NSString* inserted = [string isKindOfClass:[NSString class]] ? string : [string description];
    self.string = [self.string stringByAppendingString:inserted ?: @""];
}
@end

// GLFW creates these objects during context setup. Returning self keeps the
// object identity valid while the real OpenGL target remains in the core
// rendering surface.
