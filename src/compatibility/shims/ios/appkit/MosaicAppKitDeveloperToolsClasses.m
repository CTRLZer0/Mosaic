/*
 * Mosaic — AppKit developer-tools class surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Objective-C class identities and hierarchy used by Cocoa developer tools.
 * Changelog:
 * - 2026-09-06 — add the DVT/AppKit desktop class closure with macOS-accurate inheritance.
 */

#import "MosaicAppKitCompatPrivate.h"

// These base identities are implemented by the core/optional AppKit surfaces.
// Redeclaring their interfaces here lets this translation unit preserve the
// macOS class graph without duplicating implementations.
@interface NSResponder : MOSAICAppKitStub @end
@interface NSView : NSResponder @end
@interface NSViewController : NSResponder @end
@interface NSControl : NSView @end
@interface NSCell : MOSAICAppKitStub @end
@interface NSActionCell : NSCell @end
@interface NSTextFieldCell : NSActionCell @end
@interface NSTextField : NSControl @end
@interface NSAnimation : MOSAICAppKitStub @end
@interface NSToolbarItem : MOSAICAppKitStub @end
@interface NSTextAttachment : MOSAICAppKitStub @end
@interface NSColor : MOSAICAppKitStub @end

#define MOSAIC_DT_CLASS(name, super) \
    @interface name : super @end \
    @implementation name @end

// Intermediate public AppKit classes needed to reproduce the real hierarchy.
MOSAIC_DT_CLASS(NSCollectionViewLayout, MOSAICAppKitStub)
MOSAIC_DT_CLASS(NSImageRep, MOSAICAppKitStub)
MOSAIC_DT_CLASS(NSCatalogColor, NSColor)

// Cells and controls.
@implementation NSActionCell @end
MOSAIC_DT_CLASS(NSComboBoxCell, NSTextFieldCell)
MOSAIC_DT_CLASS(NSImageCell, NSCell)
MOSAIC_DT_CLASS(NSSearchFieldCell, NSTextFieldCell)
MOSAIC_DT_CLASS(NSSegmentedCell, NSActionCell)
MOSAIC_DT_CLASS(NSSliderCell, NSActionCell)
MOSAIC_DT_CLASS(NSTextAttachmentCell, NSCell)
MOSAIC_DT_CLASS(NSTokenAttachmentCell, NSTextAttachmentCell)
MOSAIC_DT_CLASS(NSTokenFieldCell, NSTextFieldCell)
MOSAIC_DT_CLASS(NSColorWell, NSControl)
MOSAIC_DT_CLASS(NSSegmentedControl, NSControl)
MOSAIC_DT_CLASS(NSTableView, NSControl)
MOSAIC_DT_CLASS(NSSearchField, NSTextField)
MOSAIC_DT_CLASS(NSTokenField, NSTextField)

// View hierarchy and collection/table surfaces.
// Newer developer tools reference additional AppKit view identities. These
// superclass relations are taken from the shipping macOS AppKit runtime.
MOSAIC_DT_CLASS(NSBannerView, NSView)
MOSAIC_DT_CLASS(NSClipView, NSView)
MOSAIC_DT_CLASS(NSScrollPocket, NSView)
MOSAIC_DT_CLASS(NSTableHeaderView, NSView)

MOSAIC_DT_CLASS(NSCollectionView, NSView)
MOSAIC_DT_CLASS(NSCollectionViewFlowLayout, NSCollectionViewLayout)
MOSAIC_DT_CLASS(NSCollectionViewItem, NSViewController)
MOSAIC_DT_CLASS(NSScrollView, NSView)
MOSAIC_DT_CLASS(NSTableCellView, NSView)
MOSAIC_DT_CLASS(NSTableRowView, NSView)
MOSAIC_DT_CLASS(NSOutlineView, NSTableView)
MOSAIC_DT_CLASS(NSTableColumn, MOSAICAppKitStub)

// Gesture/input identities.
MOSAIC_DT_CLASS(NSGestureRecognizer, MOSAICAppKitStub)
MOSAIC_DT_CLASS(NSClickGestureRecognizer, NSGestureRecognizer)
MOSAIC_DT_CLASS(NSPanGestureRecognizer, NSGestureRecognizer)
MOSAIC_DT_CLASS(NSPressGestureRecognizer, NSGestureRecognizer)
MOSAIC_DT_CLASS(NSPulseGestureRecognizer, NSGestureRecognizer)
MOSAIC_DT_CLASS(NSPressureConfiguration, MOSAICAppKitStub)
MOSAIC_DT_CLASS(NSTouchDevice, MOSAICAppKitStub)

// Resource/document/graphics identities.
MOSAIC_DT_CLASS(NSColorList, MOSAICAppKitStub)
MOSAIC_DT_CLASS(NSCustomImageRep, NSImageRep)
MOSAIC_DT_CLASS(NSDocumentController, MOSAICAppKitStub)
MOSAIC_DT_CLASS(NSDynamicNamedColor, NSCatalogColor)
MOSAIC_DT_CLASS(NSGradient, MOSAICAppKitStub)
MOSAIC_DT_CLASS(NSNib, MOSAICAppKitStub)
MOSAIC_DT_CLASS(NSStoryboard, MOSAICAppKitStub)
@implementation NSToolbarItem @end
MOSAIC_DT_CLASS(NSToolbarItemGroup, NSToolbarItem)
MOSAIC_DT_CLASS(NSViewAnimation, NSAnimation)
MOSAIC_DT_CLASS(NSViewCornerConfiguration, MOSAICAppKitStub)
MOSAIC_DT_CLASS(_NSCornerRadius, MOSAICAppKitStub)
MOSAIC_DT_CLASS(NSTokenAttachment, NSTextAttachment)

#undef MOSAIC_DT_CLASS
