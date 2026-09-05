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

#include <stdint.h>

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
    @"NSAccessibilityHighContrastAqua";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameAccessibilityHighContrastDarkAqua =
    @"NSAccessibilityHighContrastDarkAqua";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameAqua = @"NSAppearanceNameAqua";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameDarkAqua = @"NSAppearanceNameDarkAqua";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameVibrantDark = @"NSAppearanceNameVibrantDark";
__attribute__((used, visibility("default")))
NSString* const NSAppearanceNameVibrantLight = @"NSAppearanceNameVibrantLight";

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


