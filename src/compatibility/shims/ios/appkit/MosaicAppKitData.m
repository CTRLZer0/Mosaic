/*
 * Mosaic — AppKit data surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: AppKit scalar constants, notification names, and accessibility C entry points.
 * Changelog:
 * - 2026-08-28 — extract AppKit data exports from the compatibility facade.
 */

#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <UIKit/UIKit.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <stdint.h>

// AppKit exposes this as a process-wide double and desktop libraries such as
// SDL bind it directly before any Objective-C messaging occurs. Mosaic
// deliberately advertises the macOS 11 AppKit ABI generation (2022.0): this is
// a conservative compatibility floor for the facade, rather than mirroring the
// host Mac's newer framework version and accidentally enabling unsupported API
// branches in guests.
__attribute__((used, visibility("default")))
double NSAppKitVersionNumber = 2022.0;

// NSColorSpaceName constants (AppKit NSColorSpace.h). Guests bind these as
// global NSString data symbols; expose the real macOS string values so
// comparisons against color space names keep working on the iOS bridge.
NSString* const NSCalibratedWhiteColorSpace = @"NSCalibratedWhiteColorSpace";
NSString* const NSCalibratedBlackColorSpace = @"NSCalibratedBlackColorSpace";
NSString* const NSCalibratedRGBColorSpace = @"NSCalibratedRGBColorSpace";
NSString* const NSDeviceWhiteColorSpace = @"NSDeviceWhiteColorSpace";
NSString* const NSDeviceBlackColorSpace = @"NSDeviceBlackColorSpace";
NSString* const NSDeviceRGBColorSpace = @"NSDeviceRGBColorSpace";
NSString* const NSDeviceCMYKColorSpace = @"NSDeviceCMYKColorSpace";
NSString* const NSNamedColorSpace = @"NSNamedColorSpace";
NSString* const NSPatternColorSpace = @"NSPatternColorSpace";
NSString* const NSCustomColorSpace = @"NSCustomColorSpace";
NSString* const NSGenericRGBColorSpace = @"NSGenericRGBColorSpace";
NSString* const NSGenericGrayColorSpace = @"NSGenericGrayColorSpace";
NSString* const NSGenericCMYKColorSpace = @"NSGenericCMYKColorSpace";
NSString* const NSDisplayP3ColorSpace = @"NSDisplayP3ColorSpace";
NSString* const NSLabColorSpace = @"NSLabColorSpace";
NSString* const NSAdobeRGB1998ColorSpace = @"NSAdobeRGB1998ColorSpace";
NSString* const NSDeviceNColorSpace = @"NSDeviceNColorSpace";
NSString* const NSIndexedColorSpace = @"NSIndexedColorSpace";

__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameAccessibilityHighContrastAqua =
    @"NSAppearanceNameAccessibilityAqua";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameAccessibilityHighContrastDarkAqua =
    @"NSAppearanceNameAccessibilityDarkAqua";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameAccessibilityHighContrastSystem =
    @"NSAppearanceNameAccessibilitySystem";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameAccessibilityHighContrastVibrantDark =
    @"NSAppearanceNameAccessibilityVibrantDark";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameAccessibilityHighContrastVibrantLight =
    @"NSAppearanceNameAccessibilityVibrantLight";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameAqua = @"NSAppearanceNameAqua";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameControlStrip = @"NSAppearanceNameControlStrip";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameDarkAqua = @"NSAppearanceNameDarkAqua";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameLightContent = @"NSAppearanceNameLightContent";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameSystem = @"NSAppearanceNameSystem";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameTouchBar = @"NSAppearanceNameFunctionRow";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameVibrantDark = @"NSAppearanceNameVibrantDark";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameVibrantLight = @"NSAppearanceNameVibrantLight";

// Private AppKit accessibility key used by IDEKit. The ABI is an Objective-C
// object pointer and the runtime value was verified against macOS AppKit via
// dlsym: NSAccessibilityContentIdentifier == @"AXContent".
__attribute__((used, visibility("default")))
NSString* const NSAccessibilityContentIdentifier = @"AXContent";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilitySectionObjectKey = @"SectionObject";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilitySectionUniqueIDKey = @"SectionUniqueID";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityUIElementsKey = @"AXUIElementsKey";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityProxyAttribute = @"AXProxy";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityActivationPointAttribute = @"AXActivationPoint";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityCloseButtonAttribute = @"AXCloseButton";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityFocusedUIElementAttribute = @"AXFocusedUIElement";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityMinimizeButtonAttribute = @"AXMinimizeButton";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityZoomButtonAttribute = @"AXZoomButton";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityBusyIndicatorRole = @"AXBusyIndicator";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityLayoutAreaRole = @"AXLayoutArea";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityUnknownSubrole = @"AXUnknown";
__attribute__((used, visibility("default"))) NSString* const NSAccessibilityOpenAction = @"AXOpen";

// FlutterMacOS binds these desktop notification/text-input names directly from
// AppKit. Preserve Apple's string values while the actual lifecycle/text input
// behavior continues to flow through Mosaic's typed compatibility classes.
__attribute__((used, visibility("default")))
NSString* const NSApplicationDidChangeOcclusionStateNotification =
    @"NSApplicationDidChangeOcclusionStateNotification";
__attribute__((used, visibility("default")))
NSString* const NSTextContentTypeOneTimeCode = @"one-time-code";
__attribute__((used, visibility("default")))
NSString* const NSTextContentTypePassword = @"password";
__attribute__((used, visibility("default")))
NSString* const NSTextContentTypeUsername = @"username";

// Cocoa Bindings names (AppKit NSKeyValueBinding.h). Xcode and many desktop
// Cocoa applications bind these NSString globals directly. Values were
// verified against the macOS AppKit runtime.
typedef NSString* NSBindingName;
__attribute__((used, visibility("default"))) NSBindingName const NSContentArrayBinding = @"contentArray";
__attribute__((used, visibility("default"))) NSBindingName const NSContentArrayForMultipleSelectionBinding = @"contentArrayForMultipleSelection";
__attribute__((used, visibility("default"))) NSBindingName const NSContentBinding = @"content";
__attribute__((used, visibility("default"))) NSBindingName const NSContentObjectsBinding = @"contentObjects";
__attribute__((used, visibility("default"))) NSBindingName const NSContentSetBinding = @"contentSet";
__attribute__((used, visibility("default"))) NSBindingName const NSContentValuesBinding = @"contentValues";
__attribute__((used, visibility("default"))) NSBindingName const NSEditableBinding = @"editable";
__attribute__((used, visibility("default"))) NSBindingName const NSEnabledBinding = @"enabled";
__attribute__((used, visibility("default"))) NSBindingName const NSHiddenBinding = @"hidden";
__attribute__((used, visibility("default"))) NSBindingName const NSImageBinding = @"image";
__attribute__((used, visibility("default"))) NSBindingName const NSSelectedIndexBinding = @"selectedIndex";
__attribute__((used, visibility("default"))) NSBindingName const NSSelectedObjectBinding = @"selectedObject";
__attribute__((used, visibility("default"))) NSBindingName const NSSelectedObjectsBinding = @"selectedObjects";
__attribute__((used, visibility("default"))) NSBindingName const NSSelectedTagBinding = @"selectedTag";
__attribute__((used, visibility("default"))) NSBindingName const NSSelectionIndexesBinding = @"selectionIndexes";
__attribute__((used, visibility("default"))) NSBindingName const NSTextColorBinding = @"textColor";
__attribute__((used, visibility("default"))) NSBindingName const NSTitleBinding = @"title";
__attribute__((used, visibility("default"))) NSBindingName const NSToolTipBinding = @"toolTip";
__attribute__((used, visibility("default"))) NSBindingName const NSValueBinding = @"value";
__attribute__((used, visibility("default"))) NSBindingName const NSVisibleBinding = @"visible";

// Additional public AppKit data contracts used by developer tools. Values are
// verified from the macOS AppKit runtime rather than inferred from symbol names.
__attribute__((used, visibility("default"))) NSString* const NSAttachmentAttributeName = @"NSAttachment";
__attribute__((used, visibility("default"))) NSString* const NSBaselineOffsetAttributeName = @"NSBaselineOffset";
__attribute__((used, visibility("default"))) NSString* const NSFontDescriptorSystemDesignRounded = @"NSCTFontUIFontDesignRounded";
__attribute__((used, visibility("default"))) NSString* const NSFontFaceAttribute = @"NSFontFaceAttribute";
__attribute__((used, visibility("default"))) NSString* const NSFontFamilyAttribute = @"NSFontFamilyAttribute";
__attribute__((used, visibility("default"))) NSString* const NSFontFeatureSelectorIdentifierKey = @"CTFeatureSelectorIdentifier";
__attribute__((used, visibility("default"))) NSString* const NSFontFeatureSettingsAttribute = @"NSCTFontFeatureSettingsAttribute";
__attribute__((used, visibility("default"))) NSString* const NSFontFeatureTypeIdentifierKey = @"CTFeatureTypeIdentifier";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleBody = @"UICTFontTextStyleBody";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleCallout = @"UICTFontTextStyleCallout";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleCaption1 = @"UICTFontTextStyleCaption1";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleCaption2 = @"UICTFontTextStyleCaption2";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleFootnote = @"UICTFontTextStyleFootnote";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleHeadline = @"UICTFontTextStyleHeadline";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleLargeTitle = @"UICTFontTextStyleTitle0";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleSubheadline = @"UICTFontTextStyleSubhead";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleTitle1 = @"UICTFontTextStyleTitle1";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleTitle2 = @"UICTFontTextStyleTitle2";
__attribute__((used, visibility("default"))) NSString* const NSFontTextStyleTitle3 = @"UICTFontTextStyleTitle3";
__attribute__((used, visibility("default"))) NSString* const NSFontSlantTrait = @"NSCTFontSlantTrait";
__attribute__((used, visibility("default"))) NSString* const NSFontWidthTrait = @"NSCTFontProportionTrait";
__attribute__((used, visibility("default"))) NSString* const NSFontWeightTrait = @"NSCTFontWeightTrait";
__attribute__((used, visibility("default"))) NSString* const NSImageNameGoLeftTemplate = @"NSGoLeftTemplate";
__attribute__((used, visibility("default"))) NSString* const NSImageNameGoRightTemplate = @"NSGoRightTemplate";
__attribute__((used, visibility("default"))) NSString* const NSKernAttributeName = @"NSKern";
__attribute__((used, visibility("default"))) NSString* const NSMultipleValuesPlaceholderBindingOption = @"NSMultipleValuesPlaceholder";
__attribute__((used, visibility("default"))) NSString* const NSNoSelectionPlaceholderBindingOption = @"NSNoSelectionPlaceholder";
__attribute__((used, visibility("default"))) NSString* const NSNotApplicablePlaceholderBindingOption = @"NSNotApplicablePlaceholder";
__attribute__((used, visibility("default"))) NSString* const NSNullPlaceholderBindingOption = @"NSNullPlaceholder";
__attribute__((used, visibility("default"))) NSString* const NSObservedKeyPathKey = @"NSObservedKeyPath";
__attribute__((used, visibility("default"))) NSString* const NSObservedObjectKey = @"NSObservedObject";
__attribute__((used, visibility("default"))) NSString* const NSOptionsKey = @"NSOptions";
__attribute__((used, visibility("default"))) NSString* const NSPopoverDidCloseNotification = @"NSPopoverDidCloseNotification";
__attribute__((used, visibility("default"))) NSString* const NSPopoverDidShowNotification = @"NSPopoverDidShowNotification";
__attribute__((used, visibility("default"))) NSString* const NSPopoverWillCloseNotification = @"NSPopoverWillCloseNotification";
__attribute__((used, visibility("default"))) NSString* const NSValueTransformerBindingOption = @"NSValueTransformer";
__attribute__((used, visibility("default"))) NSString* const NSValueTransformerNameBindingOption = @"NSValueTransformerName";
__attribute__((used, visibility("default"))) NSString* const NSViewAnimationEffectKey = @"NSViewAnimationEffectKey";
__attribute__((used, visibility("default"))) NSString* const NSViewAnimationEndFrameKey = @"NSViewAnimationEndFrameKey";
__attribute__((used, visibility("default"))) NSString* const NSViewAnimationFadeInEffect = @"NSViewAnimationFadeInEffect";
__attribute__((used, visibility("default"))) NSString* const NSViewAnimationFadeOutEffect = @"NSViewAnimationFadeOutEffect";
__attribute__((used, visibility("default"))) NSString* const NSViewAnimationTargetKey = @"NSViewAnimationTargetKey";
__attribute__((used, visibility("default"))) const CGFloat NSViewNoIntrinsicMetric = -1.0;

// Public NSGraphics entry points. Mosaic draws only when the current UIKit
// thread owns a CoreGraphics context; startup/layout probes without one are safe no-ops.
void NSRectFillUsingOperation(CGRect rect, NSInteger operation) {
    (void)operation;
    CGContextRef context = UIGraphicsGetCurrentContext();
    if (context != NULL) CGContextFillRect(context, rect);
}

void NSFrameRect(CGRect rect) {
    CGContextRef context = UIGraphicsGetCurrentContext();
    if (context != NULL) CGContextStrokeRect(context, rect);
}

void NSFrameRectWithWidthUsingOperation(CGRect rect, CGFloat frameWidth, NSInteger operation) {
    (void)operation;
    CGContextRef context = UIGraphicsGetCurrentContext();
    if (context == NULL) return;
    CGContextSaveGState(context);
    CGContextSetLineWidth(context, frameWidth);
    CGContextStrokeRect(context, rect);
    CGContextRestoreGState(context);
}

__attribute__((used, visibility("default")))
void NSFrameRectWithWidth(CGRect rect, CGFloat frameWidth) {
    NSFrameRectWithWidthUsingOperation(rect, frameWidth, 2);
}

__attribute__((used, visibility("default")))
void NSRectClip(CGRect rect) {
    CGContextRef context = UIGraphicsGetCurrentContext();
    if (context != NULL) CGContextClipToRect(context, rect);
}

__attribute__((used, visibility("default")))
void NSRectFillListWithColors(const CGRect* rects, id const* colors, NSInteger count) {
    if (rects == NULL || colors == NULL || count <= 0) return;
    CGContextRef context = UIGraphicsGetCurrentContext();
    if (context == NULL) return;
    const SEL cgColorSelector = sel_registerName("CGColor");
    for (NSInteger index = 0; index < count; ++index) {
        id color = colors[index];
        if (color != nil && [color respondsToSelector:cgColorSelector]) {
            CGColorRef cgColor = ((CGColorRef (*)(id, SEL))objc_msgSend)(color, cgColorSelector);
            if (cgColor != NULL) CGContextSetFillColorWithColor(context, cgColor);
        }
        CGContextFillRect(context, rects[index]);
    }
}

__attribute__((used, visibility("default"))) void NSDisableScreenUpdates(void) {}
__attribute__((used, visibility("default"))) void NSEnableScreenUpdates(void) {}

__attribute__((used, visibility("default")))
void NSShowAnimationEffect(NSUInteger animationEffect, CGPoint centerLocation, CGSize size,
                           id animationDelegate, SEL didEndSelector, void* contextInfo) {
    (void)animationEffect;
    (void)centerLocation;
    (void)size;
    if (animationDelegate != nil && didEndSelector != NULL &&
        [animationDelegate respondsToSelector:didEndSelector]) {
        ((void (*)(id, SEL, void*))objc_msgSend)(animationDelegate, didEndSelector, contextInfo);
    }
}

__attribute__((used, visibility("default"))) void NSUpdateDynamicServices(void) {}

__attribute__((used, visibility("default")))
NSString* _NSNameFromKeyEquivalentString(NSString* keyEquivalent) {
    if (keyEquivalent.length == 0) return @"";
    if ([keyEquivalent isEqualToString:@"\t"]) return @"⇥";
    if ([keyEquivalent isEqualToString:@"\r"] || [keyEquivalent isEqualToString:@"\n"]) return @"↩";
    if ([keyEquivalent isEqualToString:@" "]) return @"Space";
    return keyEquivalent.length == 1 ? keyEquivalent.uppercaseString : keyEquivalent;
}

void NSSetFocusRingStyle(NSInteger placement) { (void)placement; }

// NSBitmapImageRepPropertyKey constants used by image encoders.
NSString* const NSImageCompressionFactor = @"NSImageCompressionFactor";

// NSApplication about-panel option keys. These are public NSString-backed
// NSAboutPanelOptionKey values. Keep the exact macOS runtime strings so guests
// can construct one options dictionary without requiring desktop AppKit.
__attribute__((used, visibility("default")))
NSString* const NSAboutPanelOptionApplicationIcon = @"ApplicationIcon";
__attribute__((used, visibility("default")))
NSString* const NSAboutPanelOptionApplicationName = @"ApplicationName";
__attribute__((used, visibility("default")))
NSString* const NSAboutPanelOptionApplicationVersion = @"ApplicationVersion";
__attribute__((used, visibility("default")))
NSString* const NSAboutPanelOptionCredits = @"Credits";
__attribute__((used, visibility("default")))
NSString* const NSAboutPanelOptionVersion = @"Version";

// NSPasteboard type constants (AppKit NSPasteboard.h). Same rationale as the
// color space names: guests bind these NSString globals by symbol.
NSString* const NSPasteboardTypeString = @"public.utf8-plain-text";
NSString* const NSPasteboardTypePDF = @"com.adobe.pdf";
NSString* const NSPasteboardTypeTIFF = @"public.tiff";
NSString* const NSPasteboardTypePNG = @"public.png";
NSString* const NSPasteboardTypeRTF = @"public.rtf";
NSString* const NSPasteboardTypeRTFD = @"com.apple.flat-rtfd";
NSString* const NSPasteboardTypeHTML = @"public.html";
NSString* const NSPasteboardTypeTabularText = @"public.utf8-tab-separated-values-text";
NSString* const NSPasteboardTypeURL = @"public.url";
NSString* const NSPasteboardTypeFileURL = @"public.file-url";
NSString* const NSPasteboardTypeColor = @"com.apple.cocoa.pasteboard.color";
NSString* const NSPasteboardTypeFindPanelSearchOptions = @"com.apple.cocoa.findpanelsearchoptions";
NSString* const NSPasteboardTypeMultipleTextSelection = @"com.apple.cocoa.pasteboard.multiple-text-selection";
NSString* const NSPasteboardTypeFont = @"com.apple.cocoa.pasteboard.character-formatting";
NSString* const NSPasteboardTypeRuler = @"com.apple.cocoa.pasteboard.paragraph-formatting";
NSString* const NSStringPboardType = @"public.utf8-plain-text";
NSString* const NSURLPboardType = @"public.url";
NSString* const NSFileContentsPboardType = @"NXFileContentsPboardType";
NSString* const NSModalPanelRunLoopMode = @"NSModalPanelRunLoopMode";
NSString* const NSFilenamesPboardType = @"NSFilenamesPboardType";
NSString* const NSTIFFPboardType = @"public.tiff";
NSString* const NSRTFPboardType = @"public.rtf";
NSString* const NSRTFDPboardType = @"com.apple.flat-rtfd";
NSString* const NSColorPboardType = @"com.apple.cocoa.pasteboard.color";
NSString* const NSHTMLPboardType = @"public.html";
NSString* const NSPDFPboardType = @"com.adobe.pdf";
NSString* const NSPostScriptPboardType = @"com.adobe.postscript";
NSString* const NSPNGPboardType = @"public.png";

// NSPasteboard URL-reading options keys (NSPasteboard.h).
NSString* const NSPasteboardURLReadingFileURLsOnlyKey =
    @"NSPasteboardURLReadingFileURLsOnlyKey";
NSString* const NSPasteboardURLReadingContentsConformToTypesKey =
    @"NSPasteboardURLReadingContentsConformToTypesKey";

// AppKit notification names (NSNotificationName). Guests observe these via
// string equality on [NSNotificationCenter defaultCenter]; expose the real
// macOS values so observers match.
typedef NSString* NSNotificationName;
NSString* const NSColorPanelColorDidChangeNotification =
    @"NSColorPanelColorDidChangeNotification";
NSString* const NSTextInputContextKeyboardSelectionDidChangeNotification =
    @"NSTextInputContextKeyboardSelectionDidChangeNotification";
__attribute__((used, visibility("default")))
NSString* const _NSTextInputContextKeyboardTypeDidChangeNotification =
    @"NSTextInputContextKeyboardTypeDidChangeNotification";
NSString* const NSApplicationDidBecomeActiveNotification =
    @"NSApplicationDidBecomeActiveNotification";
NSString* const NSApplicationDidResignActiveNotification =
    @"NSApplicationDidResignActiveNotification";
NSString* const NSApplicationWillBecomeActiveNotification =
    @"NSApplicationWillBecomeActiveNotification";
NSString* const NSApplicationWillResignActiveNotification =
    @"NSApplicationWillResignActiveNotification";
NSString* const NSApplicationDidFinishLaunchingNotification =
    @"NSApplicationDidFinishLaunchingNotification";
NSString* const NSApplicationWillFinishLaunchingNotification =
    @"NSApplicationWillFinishLaunchingNotification";
NSString* const NSApplicationWillTerminateNotification =
    @"NSApplicationWillTerminateNotification";
NSString* const NSApplicationDidHideNotification =
    @"NSApplicationDidHideNotification";
NSString* const NSApplicationDidUnhideNotification =
    @"NSApplicationDidUnhideNotification";
NSString* const NSApplicationWillHideNotification =
    @"NSApplicationWillHideNotification";
NSString* const NSApplicationWillUnhideNotification =
    @"NSApplicationWillUnhideNotification";
NSString* const NSApplicationDidUpdateNotification =
    @"NSApplicationDidUpdateNotification";
NSString* const NSApplicationWillUpdateNotification =
    @"NSApplicationWillUpdateNotification";
NSString* const NSApplicationDidChangeScreenParametersNotification =
    @"NSApplicationDidChangeScreenParametersNotification";
NSString* const NSWindowDidBecomeKeyNotification =
    @"NSWindowDidBecomeKeyNotification";
NSString* const NSWindowDidResignKeyNotification =
    @"NSWindowDidResignKeyNotification";
NSString* const NSWindowDidBecomeMainNotification =
    @"NSWindowDidBecomeMainNotification";
NSString* const NSWindowDidResignMainNotification =
    @"NSWindowDidResignMainNotification";
NSString* const NSWindowWillCloseNotification =
    @"NSWindowWillCloseNotification";
NSString* const NSWindowDidCloseNotification =
    @"NSWindowDidCloseNotification";
NSString* const NSWindowDidMiniaturizeNotification =
    @"NSWindowDidMiniaturizeNotification";
NSString* const NSWindowDidDeminiaturizeNotification =
    @"NSWindowDidDeminiaturizeNotification";
NSString* const NSWindowDidMoveNotification =
    @"NSWindowDidMoveNotification";
NSString* const NSWindowDidResizeNotification =
    @"NSWindowDidResizeNotification";
NSString* const NSWindowWillMoveNotification =
    @"NSWindowWillMoveNotification";
NSString* const NSWindowWillResizeNotification =
    @"NSWindowWillResizeNotification";
NSString* const NSWindowDidChangeScreenNotification =
    @"NSWindowDidChangeScreenNotification";
NSString* const NSWindowDidChangeOcclusionStateNotification =
    @"NSWindowDidChangeOcclusionStateNotification";
NSString* const NSWindowDidChangeBackingPropertiesNotification =
    @"NSWindowDidChangeBackingPropertiesNotification";
NSString* const NSWindowDidChangeBackingLocalizedByDeviceNotification =
    @"NSWindowDidChangeBackingLocalizedByDeviceNotification";
NSString* const NSViewFrameDidChangeNotification =
    @"NSViewFrameDidChangeNotification";
NSString* const NSViewBoundsDidChangeNotification =
    @"NSViewBoundsDidChangeNotification";
NSString* const NSTextDidChangeNotification =
    @"NSTextDidChangeNotification";
NSString* const NSTextDidBeginEditingNotification =
    @"NSTextDidBeginEditingNotification";
NSString* const NSTextDidEndEditingNotification =
    @"NSTextDidEndEditingNotification";
NSString* const NSTextStorageDidProcessEditingNotification =
    @"NSTextStorageDidProcessEditingNotification";
NSString* const NSTextViewDidChangeSelectionNotification =
    @"NSTextViewDidChangeSelectionNotification";
NSString* const NSControlTextDidChangeNotification =
    @"NSControlTextDidChangeNotification";
NSString* const NSControlTextDidBeginEditingNotification =
    @"NSControlTextDidBeginEditingNotification";
NSString* const NSControlTextDidEndEditingNotification =
    @"NSControlTextDidEndEditingNotification";
NSString* const NSFontSetChangedNotification =
    @"NSFontSetChangedNotification";
NSString* const NSPasteboardChangedNotification =
    @"NSPasteboardChangedNotification";
NSString* const NSMenuDidAddItemNotification =
    @"NSMenuDidAddItemNotification";
NSString* const NSMenuDidChangeItemNotification =
    @"NSMenuDidChangeItemNotification";
NSString* const NSMenuWillSendActionNotification =
    @"NSMenuWillSendActionNotification";
__attribute__((visibility("default"), used))
NSString* const NSMenuDidBeginTrackingNotification =
    @"NSMenuDidBeginTrackingNotification";
NSString* const NSMenuDidEndTrackingNotification =
    @"NSMenuDidEndTrackingNotification";
NSString* const NSWorkspaceDidActivateApplicationNotification =
    @"NSWorkspaceDidActivateApplicationNotification";
NSString* const NSWorkspaceDidTerminateApplicationNotification =
    @"NSWorkspaceDidTerminateApplicationNotification";
NSString* const NSWorkspaceDidLaunchApplicationNotification =
    @"NSWorkspaceDidLaunchApplicationNotification";

// Qt's Cocoa platform plugin binds this exported AppKit constant while the
// plugin image is loaded. Keep the real role value so accessibility metadata
// remains meaningful if a guest later enables that path.
__attribute__((used, visibility("default")))
NSString* const NSAccessibilityApplicationRole = @"AXApplication";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilityGrowAreaRole = @"AXGrowArea";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilityMenuButtonRole = @"AXMenuButton";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilityRaiseAction = @"AXRaise";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilitySearchFieldSubrole = @"AXSearchField";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilitySplitGroupRole = @"AXSplitGroup";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilitySwitchSubrole = @"AXSwitch";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilityTabButtonSubrole = @"AXTabButton";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilityUnknownRole = @"AXUnknown";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilityValueIndicatorRole = @"AXValueIndicator";
__attribute__((used, visibility("default")))
NSString* const NSAccessibilityWindowRole = @"AXWindow";

// AppKit's depth helper is a scalar C API, not a data symbol. Keep its
// prototype-compatible ABI and return the canonical RGB bit depth values.
__attribute__((used, visibility("default")))
NSInteger NSBitsPerPixelFromDepth(int32_t depth) {
    switch (depth) {
        case 0x208:
            return 24;
        case 0x210:
            return 64;
        case 0x220:
            return 128;
        default:
            return 0;
    }
}

// AppKit accessibility C entry points (NSAccessibility.h) are the only
// AppKit surface not based on classes or methods. Inert entry points let the
// guest load while keeping accessibility passive.
__attribute__((visibility("default")))
id NSAccessibilityUnignoredAncestor(id element) {
    (void)element;
    return nil;
}
__attribute__((visibility("default")))
id NSAccessibilityUnignoredDescendant(id element) {
    (void)element;
    return nil;
}
__attribute__((visibility("default")))
NSArray* NSAccessibilityUnignoredChildren(NSArray* originalChildren) {
    (void)originalChildren;
    return nil;
}
__attribute__((visibility("default")))
id NSAccessibilityUnignoredChildrenForOnlyChild(id originalChild) {
    (void)originalChild;
    return nil;
}

__attribute__((used, visibility("default")))
CGRect NSAccessibilityFrameInView(id parentView, CGRect frame) {
    if (parentView == nil) return frame;
    const SEL convertRect = sel_registerName("convertRect:toView:");
    if ([parentView respondsToSelector:convertRect]) {
        frame = ((CGRect (*)(id, SEL, CGRect, id))objc_msgSend)(parentView, convertRect, frame, nil);
    }
    const SEL windowSelector = sel_registerName("window");
    id window = [parentView respondsToSelector:windowSelector]
        ? ((id (*)(id, SEL))objc_msgSend)(parentView, windowSelector) : nil;
    const SEL toScreen = sel_registerName("convertRectToScreen:");
    if (window != nil && [window respondsToSelector:toScreen]) {
        frame = ((CGRect (*)(id, SEL, CGRect))objc_msgSend)(window, toScreen, frame);
    }
    return frame;
}

__attribute__((used, visibility("default")))
CGPoint NSAccessibilityPointInView(id parentView, CGPoint point) {
    if (parentView == nil) return point;
    const SEL convertPoint = sel_registerName("convertPoint:toView:");
    if ([parentView respondsToSelector:convertPoint]) {
        point = ((CGPoint (*)(id, SEL, CGPoint, id))objc_msgSend)(parentView, convertPoint, point, nil);
    }
    const SEL windowSelector = sel_registerName("window");
    id window = [parentView respondsToSelector:windowSelector]
        ? ((id (*)(id, SEL))objc_msgSend)(parentView, windowSelector) : nil;
    const SEL toScreen = sel_registerName("convertPointToScreen:");
    if (window != nil && [window respondsToSelector:toScreen]) {
        point = ((CGPoint (*)(id, SEL, CGPoint))objc_msgSend)(window, toScreen, point);
    }
    return point;
}

__attribute__((used, visibility("default")))
NSString* NSAccessibilityRoleDescriptionForUIElement(id element) {
    if (element == nil) return nil;
    for (NSString* selectorName in @[@"accessibilityRoleDescription", @"accessibilityRole"]) {
        SEL selector = NSSelectorFromString(selectorName);
        if ([element respondsToSelector:selector]) {
            id value = ((id (*)(id, SEL))objc_msgSend)(element, selector);
            if ([value isKindOfClass:NSString.class] && [value length] > 0) return value;
        }
    }
    return NSStringFromClass([element class]);
}


