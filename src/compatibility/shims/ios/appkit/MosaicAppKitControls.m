/*
 * Mosaic — typed AppKit control compatibility surfaces
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: behavioral state for common AppKit controls required by Qt/Cocoa.
 * Changelog:
 * - 2026-08-28 — keep the control layer Objective-C-only and warning-clean.
 * - 2026-08-28 — replace loader-only control identities with typed stateful APIs.
 */

#import <Foundation/Foundation.h>
#import <objc/runtime.h>

// This file deliberately installs methods by Objective-C runtime name instead
// of redeclaring AppKit classes. The compatibility classes live in sibling
// surfaces and are all registered before +load runs. class_addMethod preserves
// a stronger implementation if one is introduced later: this module only fills
// methods that are still absent.

static char kEnabledKey;
static char kEditableKey;
static char kContinuousKey;
static char kIndeterminateKey;
static char kDisplayedWhenStoppedKey;
static char kAnimatingKey;
static char kVerticalKey;
static char kCompletesKey;
static char kDoubleValueKey;
static char kMinValueKey;
static char kMaxValueKey;
static char kIncrementKey;
static char kIntegerValueKey;
static char kSelectedIndexKey;
static char kNumberOfTickMarksKey;
static char kStyleKey;
static char kControlSizeKey;
static char kDividerStyleKey;
static char kBoxTypeKey;
static char kBorderTypeKey;
static char kTitlePositionKey;
static char kImageScalingKey;
static char kImageAlignmentKey;
static char kButtonTypeKey;
static char kBezelStyleKey;
static char kStateKey;
static char kTagKey;
static char kObjectValueKey;
static char kStringValueKey;
static char kTitleKey;
static char kImageKey;
static char kTargetKey;
static char kActionKey;
static char kContentViewKey;
static char kItemsKey;
static char kKeyEquivalentKey;

static NSNumber* MosaicNumber(id object, const void* key) {
    id value = objc_getAssociatedObject(object, key);
    return [value isKindOfClass:NSNumber.class] ? value : nil;
}

static void MosaicSetNumber(id object, const void* key, NSNumber* value) {
    objc_setAssociatedObject(object, key, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static id MosaicObject(id object, const void* key) {
    return objc_getAssociatedObject(object, key);
}

static void MosaicSetObject(id object, const void* key, id value) {
    objc_setAssociatedObject(object, key, value, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

static NSMutableArray* MosaicItems(id object) {
    NSMutableArray* items = MosaicObject(object, &kItemsKey);
    if (items == nil) {
        items = [NSMutableArray array];
        MosaicSetObject(object, &kItemsKey, items);
    }
    return items;
}

static BOOL MosaicBool(id self, SEL _cmd, const void* key, BOOL defaultValue) {
    (void)_cmd;
    NSNumber* value = MosaicNumber(self, key);
    return value != nil ? value.boolValue : defaultValue;
}

static NSInteger MosaicInteger(id self, SEL _cmd, const void* key, NSInteger defaultValue) {
    (void)_cmd;
    NSNumber* value = MosaicNumber(self, key);
    return value != nil ? value.integerValue : defaultValue;
}

static double MosaicDouble(id self, SEL _cmd, const void* key, double defaultValue) {
    (void)_cmd;
    NSNumber* value = MosaicNumber(self, key);
    return value != nil ? value.doubleValue : defaultValue;
}

static void MosaicInstall(Class cls, const char* selectorName, IMP implementation,
                          const char* types) {
    if (cls == Nil) return;
    SEL selector = sel_registerName(selectorName);
    if (class_getInstanceMethod(cls, selector) == NULL) {
        class_addMethod(cls, selector, implementation, types);
    }
}

static void MosaicInstallClass(Class cls, const char* selectorName, IMP implementation,
                               const char* types) {
    if (cls == Nil) return;
    SEL selector = sel_registerName(selectorName);
    if (class_getClassMethod(cls, selector) == NULL) {
        class_addMethod(object_getClass(cls), selector, implementation, types);
    }
}

// MARK: - Shared NSControl / NSCell state

static void SetEnabled(id self, SEL _cmd, BOOL value) {
    (void)_cmd; MosaicSetNumber(self, &kEnabledKey, @(value));
}
static BOOL IsEnabled(id self, SEL _cmd) { return MosaicBool(self, _cmd, &kEnabledKey, YES); }
static void SetEditable(id self, SEL _cmd, BOOL value) {
    (void)_cmd; MosaicSetNumber(self, &kEditableKey, @(value));
}
static BOOL IsEditable(id self, SEL _cmd) { return MosaicBool(self, _cmd, &kEditableKey, YES); }
static void SetContinuous(id self, SEL _cmd, BOOL value) {
    (void)_cmd; MosaicSetNumber(self, &kContinuousKey, @(value));
}
static BOOL IsContinuous(id self, SEL _cmd) { return MosaicBool(self, _cmd, &kContinuousKey, NO); }
static void SetTag(id self, SEL _cmd, NSInteger value) {
    (void)_cmd; MosaicSetNumber(self, &kTagKey, @(value));
}
static NSInteger Tag(id self, SEL _cmd) { return MosaicInteger(self, _cmd, &kTagKey, 0); }
static void SetState(id self, SEL _cmd, NSInteger value) {
    (void)_cmd; MosaicSetNumber(self, &kStateKey, @(value));
}
static NSInteger State(id self, SEL _cmd) { return MosaicInteger(self, _cmd, &kStateKey, 0); }
static void SetDoubleValue(id self, SEL _cmd, double value) {
    (void)_cmd; MosaicSetNumber(self, &kDoubleValueKey, @(value));
}
static double DoubleValue(id self, SEL _cmd) { return MosaicDouble(self, _cmd, &kDoubleValueKey, 0.0); }
static void SetIntegerValue(id self, SEL _cmd, NSInteger value) {
    (void)_cmd; MosaicSetNumber(self, &kIntegerValueKey, @(value));
}
static NSInteger IntegerValue(id self, SEL _cmd) {
    NSNumber* explicitValue = MosaicNumber(self, &kIntegerValueKey);
    return explicitValue != nil ? explicitValue.integerValue : (NSInteger)DoubleValue(self, _cmd);
}
static void SetObjectValue(id self, SEL _cmd, id value) {
    (void)_cmd; MosaicSetObject(self, &kObjectValueKey, value);
}
static id ObjectValue(id self, SEL _cmd) { (void)_cmd; return MosaicObject(self, &kObjectValueKey); }
static void SetStringValue(id self, SEL _cmd, NSString* value) {
    (void)_cmd; MosaicSetObject(self, &kStringValueKey, [value copy] ?: @"");
}
static NSString* StringValue(id self, SEL _cmd) {
    (void)_cmd;
    NSString* value = MosaicObject(self, &kStringValueKey);
    return [value isKindOfClass:NSString.class] ? value : @"";
}
static void SetTitle(id self, SEL _cmd, NSString* value) {
    (void)_cmd; MosaicSetObject(self, &kTitleKey, [value copy] ?: @"");
}
static NSString* Title(id self, SEL _cmd) {
    (void)_cmd;
    NSString* value = MosaicObject(self, &kTitleKey);
    return [value isKindOfClass:NSString.class] ? value : @"";
}
static void SetImage(id self, SEL _cmd, id value) {
    (void)_cmd; MosaicSetObject(self, &kImageKey, value);
}
static id Image(id self, SEL _cmd) { (void)_cmd; return MosaicObject(self, &kImageKey); }
static void SetTarget(id self, SEL _cmd, id value) {
    (void)_cmd; objc_setAssociatedObject(self, &kTargetKey, value, OBJC_ASSOCIATION_ASSIGN);
}
static id Target(id self, SEL _cmd) { (void)_cmd; return MosaicObject(self, &kTargetKey); }
static void SetAction(id self, SEL _cmd, SEL value) {
    (void)_cmd; MosaicSetObject(self, &kActionKey, NSStringFromSelector(value));
}
static SEL Action(id self, SEL _cmd) {
    (void)_cmd;
    NSString* value = MosaicObject(self, &kActionKey);
    return value.length > 0 ? NSSelectorFromString(value) : NULL;
}

static void InstallControlState(Class cls) {
    MosaicInstall(cls, "setEnabled:", (IMP)SetEnabled, "v@:B");
    MosaicInstall(cls, "isEnabled", (IMP)IsEnabled, "B@:");
    MosaicInstall(cls, "setEditable:", (IMP)SetEditable, "v@:B");
    MosaicInstall(cls, "isEditable", (IMP)IsEditable, "B@:");
    MosaicInstall(cls, "setContinuous:", (IMP)SetContinuous, "v@:B");
    MosaicInstall(cls, "isContinuous", (IMP)IsContinuous, "B@:");
    MosaicInstall(cls, "setTag:", (IMP)SetTag, "v@:q");
    MosaicInstall(cls, "tag", (IMP)Tag, "q@:");
    MosaicInstall(cls, "setState:", (IMP)SetState, "v@:q");
    MosaicInstall(cls, "state", (IMP)State, "q@:");
    MosaicInstall(cls, "setDoubleValue:", (IMP)SetDoubleValue, "v@:d");
    MosaicInstall(cls, "doubleValue", (IMP)DoubleValue, "d@:");
    MosaicInstall(cls, "setIntegerValue:", (IMP)SetIntegerValue, "v@:q");
    MosaicInstall(cls, "integerValue", (IMP)IntegerValue, "q@:");
    MosaicInstall(cls, "setObjectValue:", (IMP)SetObjectValue, "v@:@");
    MosaicInstall(cls, "objectValue", (IMP)ObjectValue, "@@:");
    MosaicInstall(cls, "setStringValue:", (IMP)SetStringValue, "v@:@");
    MosaicInstall(cls, "stringValue", (IMP)StringValue, "@@:");
    MosaicInstall(cls, "setTarget:", (IMP)SetTarget, "v@:@");
    MosaicInstall(cls, "target", (IMP)Target, "@@:");
    MosaicInstall(cls, "setAction:", (IMP)SetAction, "v@::");
    MosaicInstall(cls, "action", (IMP)Action, ":@:");
}

// MARK: - NSComboBox

static void ComboAddItem(id self, SEL _cmd, id value) {
    (void)_cmd;
    if (value != nil) [MosaicItems(self) addObject:value];
}
static void ComboAddItems(id self, SEL _cmd, NSArray* values) {
    (void)_cmd;
    if ([values isKindOfClass:NSArray.class]) [MosaicItems(self) addObjectsFromArray:values];
}
static void ComboRemoveAll(id self, SEL _cmd) {
    (void)_cmd;
    [MosaicItems(self) removeAllObjects];
    MosaicSetNumber(self, &kSelectedIndexKey, @(-1));
}
static NSInteger ComboCount(id self, SEL _cmd) {
    (void)_cmd; return (NSInteger)MosaicItems(self).count;
}
static void ComboSelect(id self, SEL _cmd, NSInteger index) {
    (void)_cmd;
    NSInteger count = (NSInteger)MosaicItems(self).count;
    MosaicSetNumber(self, &kSelectedIndexKey, @((index >= 0 && index < count) ? index : -1));
}
static NSInteger ComboSelectedIndex(id self, SEL _cmd) {
    return MosaicInteger(self, _cmd, &kSelectedIndexKey, -1);
}
static id ComboSelectedObject(id self, SEL _cmd) {
    NSInteger index = ComboSelectedIndex(self, _cmd);
    NSArray* items = MosaicItems(self);
    return index >= 0 && index < (NSInteger)items.count ? items[(NSUInteger)index] : nil;
}
static void SetCompletes(id self, SEL _cmd, BOOL value) {
    (void)_cmd; MosaicSetNumber(self, &kCompletesKey, @(value));
}
static BOOL Completes(id self, SEL _cmd) { return MosaicBool(self, _cmd, &kCompletesKey, NO); }

// MARK: - NSProgressIndicator

static void SetIndeterminate(id self, SEL _cmd, BOOL value) {
    (void)_cmd; MosaicSetNumber(self, &kIndeterminateKey, @(value));
}
static BOOL IsIndeterminate(id self, SEL _cmd) {
    return MosaicBool(self, _cmd, &kIndeterminateKey, YES);
}
static void SetDisplayedWhenStopped(id self, SEL _cmd, BOOL value) {
    (void)_cmd; MosaicSetNumber(self, &kDisplayedWhenStoppedKey, @(value));
}
static BOOL IsDisplayedWhenStopped(id self, SEL _cmd) {
    return MosaicBool(self, _cmd, &kDisplayedWhenStoppedKey, YES);
}
static void StartAnimation(id self, SEL _cmd, id sender) {
    (void)_cmd; (void)sender; MosaicSetNumber(self, &kAnimatingKey, @YES);
}
static void StopAnimation(id self, SEL _cmd, id sender) {
    (void)_cmd; (void)sender; MosaicSetNumber(self, &kAnimatingKey, @NO);
}
static BOOL IsAnimating(id self, SEL _cmd) {
    return MosaicBool(self, _cmd, &kAnimatingKey, NO);
}

// MARK: - Numeric/enumerated control properties

#define MOSAIC_NUMBER_ACCESSORS(Name, key, Default) \
static void Set##Name(id self, SEL _cmd, double value) { \
    (void)_cmd; MosaicSetNumber(self, &key, @(value)); \
} \
static double Name(id self, SEL _cmd) { return MosaicDouble(self, _cmd, &key, Default); }

MOSAIC_NUMBER_ACCESSORS(MinValue, kMinValueKey, 0.0)
MOSAIC_NUMBER_ACCESSORS(MaxValue, kMaxValueKey, 100.0)
MOSAIC_NUMBER_ACCESSORS(Increment, kIncrementKey, 1.0)
#undef MOSAIC_NUMBER_ACCESSORS

#define MOSAIC_INTEGER_ACCESSORS(Name, key, Default) \
static void Set##Name(id self, SEL _cmd, NSInteger value) { \
    (void)_cmd; MosaicSetNumber(self, &key, @(value)); \
} \
static NSInteger Name(id self, SEL _cmd) { return MosaicInteger(self, _cmd, &key, Default); }

// `Style` is a global typedef in Apple's MacTypes.h; keep the generated
// accessor name distinct while preserving the AppKit selector spelling.
MOSAIC_INTEGER_ACCESSORS(ProgressStyle, kStyleKey, 0)
MOSAIC_INTEGER_ACCESSORS(ControlSize, kControlSizeKey, 0)
MOSAIC_INTEGER_ACCESSORS(NumberOfTickMarks, kNumberOfTickMarksKey, 0)
MOSAIC_INTEGER_ACCESSORS(DividerStyle, kDividerStyleKey, 0)
MOSAIC_INTEGER_ACCESSORS(BoxType, kBoxTypeKey, 0)
MOSAIC_INTEGER_ACCESSORS(BorderType, kBorderTypeKey, 0)
MOSAIC_INTEGER_ACCESSORS(TitlePosition, kTitlePositionKey, 0)
MOSAIC_INTEGER_ACCESSORS(ImageScaling, kImageScalingKey, 0)
MOSAIC_INTEGER_ACCESSORS(ImageAlignment, kImageAlignmentKey, 0)
MOSAIC_INTEGER_ACCESSORS(ButtonType, kButtonTypeKey, 0)
MOSAIC_INTEGER_ACCESSORS(BezelStyle, kBezelStyleKey, 0)
#undef MOSAIC_INTEGER_ACCESSORS

static void SetVertical(id self, SEL _cmd, BOOL value) {
    (void)_cmd; MosaicSetNumber(self, &kVerticalKey, @(value));
}
static BOOL IsVertical(id self, SEL _cmd) {
    return MosaicBool(self, _cmd, &kVerticalKey, NO);
}
static void NoopVoid(id self, SEL _cmd) { (void)self; (void)_cmd; }

static void SetContentView(id self, SEL _cmd, id value) {
    (void)_cmd; MosaicSetObject(self, &kContentViewKey, value);
}
static id ContentView(id self, SEL _cmd) {
    (void)_cmd; return MosaicObject(self, &kContentViewKey);
}
static void SetKeyEquivalent(id self, SEL _cmd, NSString* value) {
    (void)_cmd; MosaicSetObject(self, &kKeyEquivalentKey, [value copy] ?: @"");
}
static NSString* KeyEquivalent(id self, SEL _cmd) {
    (void)_cmd;
    NSString* value = MosaicObject(self, &kKeyEquivalentKey);
    return [value isKindOfClass:NSString.class] ? value : @"";
}

static void InstallComboBox(Class cls) {
    InstallControlState(cls);
    MosaicInstall(cls, "addItemWithObjectValue:", (IMP)ComboAddItem, "v@:@");
    MosaicInstall(cls, "addItemsWithObjectValues:", (IMP)ComboAddItems, "v@:@");
    MosaicInstall(cls, "removeAllItems", (IMP)ComboRemoveAll, "v@:");
    MosaicInstall(cls, "numberOfItems", (IMP)ComboCount, "q@:");
    MosaicInstall(cls, "selectItemAtIndex:", (IMP)ComboSelect, "v@:q");
    MosaicInstall(cls, "indexOfSelectedItem", (IMP)ComboSelectedIndex, "q@:");
    MosaicInstall(cls, "objectValueOfSelectedItem", (IMP)ComboSelectedObject, "@@:");
    MosaicInstall(cls, "setCompletes:", (IMP)SetCompletes, "v@:B");
    MosaicInstall(cls, "completes", (IMP)Completes, "B@:");
}

static void InstallProgressIndicator(Class cls) {
    InstallControlState(cls);
    MosaicInstall(cls, "setIndeterminate:", (IMP)SetIndeterminate, "v@:B");
    MosaicInstall(cls, "isIndeterminate", (IMP)IsIndeterminate, "B@:");
    MosaicInstall(cls, "setDisplayedWhenStopped:", (IMP)SetDisplayedWhenStopped, "v@:B");
    MosaicInstall(cls, "isDisplayedWhenStopped", (IMP)IsDisplayedWhenStopped, "B@:");
    MosaicInstall(cls, "startAnimation:", (IMP)StartAnimation, "v@:@");
    MosaicInstall(cls, "stopAnimation:", (IMP)StopAnimation, "v@:@");
    MosaicInstall(cls, "isAnimating", (IMP)IsAnimating, "B@:");
    MosaicInstall(cls, "setStyle:", (IMP)SetProgressStyle, "v@:q");
    MosaicInstall(cls, "style", (IMP)ProgressStyle, "q@:");
    MosaicInstall(cls, "setControlSize:", (IMP)SetControlSize, "v@:q");
    MosaicInstall(cls, "controlSize", (IMP)ControlSize, "q@:");
    MosaicInstall(cls, "setMinValue:", (IMP)SetMinValue, "v@:d");
    MosaicInstall(cls, "minValue", (IMP)MinValue, "d@:");
    MosaicInstall(cls, "setMaxValue:", (IMP)SetMaxValue, "v@:d");
    MosaicInstall(cls, "maxValue", (IMP)MaxValue, "d@:");
}

static void InstallSlider(Class cls) {
    InstallControlState(cls);
    MosaicInstall(cls, "setMinValue:", (IMP)SetMinValue, "v@:d");
    MosaicInstall(cls, "minValue", (IMP)MinValue, "d@:");
    MosaicInstall(cls, "setMaxValue:", (IMP)SetMaxValue, "v@:d");
    MosaicInstall(cls, "maxValue", (IMP)MaxValue, "d@:");
    MosaicInstall(cls, "setNumberOfTickMarks:", (IMP)SetNumberOfTickMarks, "v@:q");
    MosaicInstall(cls, "numberOfTickMarks", (IMP)NumberOfTickMarks, "q@:");
}

static void InstallSplitView(Class cls) {
    MosaicInstall(cls, "setVertical:", (IMP)SetVertical, "v@:B");
    MosaicInstall(cls, "isVertical", (IMP)IsVertical, "B@:");
    MosaicInstall(cls, "setDividerStyle:", (IMP)SetDividerStyle, "v@:q");
    MosaicInstall(cls, "dividerStyle", (IMP)DividerStyle, "q@:");
    MosaicInstall(cls, "adjustSubviews", (IMP)NoopVoid, "v@:");
}

static void InstallBox(Class cls) {
    MosaicInstall(cls, "setTitle:", (IMP)SetTitle, "v@:@");
    MosaicInstall(cls, "title", (IMP)Title, "@@:");
    MosaicInstall(cls, "setBoxType:", (IMP)SetBoxType, "v@:q");
    MosaicInstall(cls, "boxType", (IMP)BoxType, "q@:");
    MosaicInstall(cls, "setBorderType:", (IMP)SetBorderType, "v@:q");
    MosaicInstall(cls, "borderType", (IMP)BorderType, "q@:");
    MosaicInstall(cls, "setTitlePosition:", (IMP)SetTitlePosition, "v@:q");
    MosaicInstall(cls, "titlePosition", (IMP)TitlePosition, "q@:");
    MosaicInstall(cls, "setContentView:", (IMP)SetContentView, "v@:@");
    MosaicInstall(cls, "contentView", (IMP)ContentView, "@@:");
}

static void InstallImageView(Class cls) {
    MosaicInstall(cls, "setImage:", (IMP)SetImage, "v@:@");
    MosaicInstall(cls, "image", (IMP)Image, "@@:");
    MosaicInstall(cls, "setImageScaling:", (IMP)SetImageScaling, "v@:q");
    MosaicInstall(cls, "imageScaling", (IMP)ImageScaling, "q@:");
    MosaicInstall(cls, "setImageAlignment:", (IMP)SetImageAlignment, "v@:q");
    MosaicInstall(cls, "imageAlignment", (IMP)ImageAlignment, "q@:");
}

static void InstallCell(Class cls) {
    InstallControlState(cls);
    MosaicInstall(cls, "setTitle:", (IMP)SetTitle, "v@:@");
    MosaicInstall(cls, "title", (IMP)Title, "@@:");
    MosaicInstall(cls, "setImage:", (IMP)SetImage, "v@:@");
    MosaicInstall(cls, "image", (IMP)Image, "@@:");
}

static void InstallButtonCell(Class cls) {
    InstallCell(cls);
    MosaicInstall(cls, "setButtonType:", (IMP)SetButtonType, "v@:q");
    MosaicInstall(cls, "buttonType", (IMP)ButtonType, "q@:");
    MosaicInstall(cls, "setBezelStyle:", (IMP)SetBezelStyle, "v@:q");
    MosaicInstall(cls, "bezelStyle", (IMP)BezelStyle, "q@:");
    MosaicInstall(cls, "setKeyEquivalent:", (IMP)SetKeyEquivalent, "v@:@");
    MosaicInstall(cls, "keyEquivalent", (IMP)KeyEquivalent, "@@:");
}

static void InstallStepperCell(Class cls) {
    InstallCell(cls);
    MosaicInstall(cls, "setMinValue:", (IMP)SetMinValue, "v@:d");
    MosaicInstall(cls, "minValue", (IMP)MinValue, "d@:");
    MosaicInstall(cls, "setMaxValue:", (IMP)SetMaxValue, "v@:d");
    MosaicInstall(cls, "maxValue", (IMP)MaxValue, "d@:");
    MosaicInstall(cls, "setIncrement:", (IMP)SetIncrement, "v@:d");
    MosaicInstall(cls, "increment", (IMP)Increment, "d@:");
}

// NSScrollerStyleLegacy = 0. Overlay (1) makes QMacStyle treat scrollbars as
// transient and then draw via -[NSScroller drawKnob], which we do not implement.
static NSInteger PreferredScrollerStyle(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return 0;
}

static double ScrollerWidthForControlSizeStyle(id self, SEL _cmd, NSInteger controlSize,
                                               NSInteger scrollerStyle) {
    (void)self;
    (void)_cmd;
    (void)scrollerStyle;
    switch (controlSize) {
        case 1: return 11.0; // NSControlSizeSmall
        case 2: return 9.0;  // NSControlSizeMini
        default: return 15.0;
    }
}

static void InstallScroller(Class cls) {
    MosaicInstallClass(cls, "preferredScrollerStyle", (IMP)PreferredScrollerStyle, "q@:");
    MosaicInstallClass(cls, "scrollerWidthForControlSize:scrollerStyle:",
                       (IMP)ScrollerWidthForControlSizeStyle, "d@:qq");
}

@interface MOSAICAppKitControlInstaller : NSObject
@end

@implementation MOSAICAppKitControlInstaller
+ (void)load {
    InstallControlState(NSClassFromString(@"NSControl"));
    InstallComboBox(NSClassFromString(@"NSComboBox"));
    InstallProgressIndicator(NSClassFromString(@"NSProgressIndicator"));
    InstallSlider(NSClassFromString(@"NSSlider"));
    InstallSplitView(NSClassFromString(@"NSSplitView"));
    InstallBox(NSClassFromString(@"NSBox"));
    InstallImageView(NSClassFromString(@"NSImageView"));
    InstallCell(NSClassFromString(@"NSCell"));
    InstallButtonCell(NSClassFromString(@"NSButtonCell"));
    InstallStepperCell(NSClassFromString(@"NSStepperCell"));
    InstallScroller(NSClassFromString(@"NSScroller"));
}
@end
