/*
 * Mosaic — native Qt QPA host bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: consumes generation-bound QPA service notifications in the mobile
 * host. Software keyboard input reuses MosaicGuestInputView/UIKeyInput and the
 * existing InputRing v3; URL requests stay outside the isolated runner.
 */
#import "MosaicGuestConsoleController.h"

#import "MosaicGuestInputView.h"
#import "MosaicInputTransport.h"
#import "MosaicKeyboardAccessoryView.h"
#import "MosaicKeyboardPreferences.h"
#import "MosaicRunnerTransport.h"

#import <objc/runtime.h>
#import <notify.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicQtNotificationLeaseKey = &kMosaicQtNotificationLeaseKey;
static const void* kMosaicQtSoftwareKeyboardEnabledKey = &kMosaicQtSoftwareKeyboardEnabledKey;
static const void* kMosaicQtInputKeyKey = &kMosaicQtInputKeyKey;
static const void* kMosaicQtKeyboardAccessoryKey = &kMosaicQtKeyboardAccessoryKey;
static IMP MosaicOriginalGuestInputViewInputView = NULL;
static IMP MosaicOriginalGuestInputViewInputAccessoryView = NULL;
static IMP MosaicOriginalGuestInputViewInsertText = NULL;

@interface MosaicQtNotificationLease : NSObject
@property(nonatomic, strong) NSMutableArray<NSNumber*>* tokens;
@end

@implementation MosaicQtNotificationLease
- (instancetype)init {
    self = [super init];
    if (self != nil) _tokens = [NSMutableArray array];
    return self;
}
- (void)dealloc {
    for (NSNumber* token in _tokens) notify_cancel(token.intValue);
}
@end

@interface MosaicGuestConsoleController (MosaicQtBridgePrivate)
@property(nonatomic, copy, nullable) NSString* guestInputKey;
@property(nonatomic, strong) MosaicGuestInputView* guestImageView;
- (void)mosaic_qt_setGuestInputKey:(nullable NSString*)inputKey;
@end

static NSString* MosaicQtNotificationName(NSString* channel, NSString* inputKey) {
    if (channel.length == 0 || inputKey.length == 0) return nil;
    return [NSString stringWithFormat:@"dev.mosaic.qt.%@.%@", channel, inputKey];
}

static UIView* MosaicQtGuestInputViewInputView(id self, SEL selector) {
    NSNumber* enabled = objc_getAssociatedObject(self, kMosaicQtSoftwareKeyboardEnabledKey);
    if (enabled.boolValue) return nil;  // UIKit supplies the normal software keyboard.
    return MosaicOriginalGuestInputViewInputView != NULL
        ? ((UIView* (*)(id, SEL))MosaicOriginalGuestInputViewInputView)(self, selector)
        : [[UIView alloc] initWithFrame:CGRectZero];
}

static void MosaicQtSendAccessoryKey(id view, NSUInteger keyCode,
                                     NSString* characters, NSUInteger modifiers) {
    NSString* inputKey = objc_getAssociatedObject(view, kMosaicQtInputKeyKey);
    if (inputKey.length == 0) return;
    MOSAICGuestInputEvent event = {};
    event.kind = MOSAICGuestInputKindKeyDown;
    event.keyCode = (uint32_t)keyCode;
    event.modifiers = (uint32_t)modifiers;
    (void)MOSAICSendGuestTypedInputEvent(inputKey, &event, characters ?: @"");
    event.kind = MOSAICGuestInputKindKeyUp;
    (void)MOSAICSendGuestTypedInputEvent(inputKey, &event, characters ?: @"");
}

static UIView* MosaicQtGuestInputViewInputAccessoryView(id self, SEL selector) {
    NSNumber* enabled = objc_getAssociatedObject(self, kMosaicQtSoftwareKeyboardEnabledKey);
    if (!enabled.boolValue || !MOSAICKeyboardAccessoryEnabled()) {
        return MosaicOriginalGuestInputViewInputAccessoryView != NULL
            ? ((UIView* (*)(id, SEL))MosaicOriginalGuestInputViewInputAccessoryView)(self, selector)
            : nil;
    }
    MosaicKeyboardAccessoryView* accessory = objc_getAssociatedObject(self, kMosaicQtKeyboardAccessoryKey);
    if (accessory == nil) {
        __weak id weakView = self;
        accessory = [[MosaicKeyboardAccessoryView alloc] initWithKeyHandler:^(
            NSString* identifier, NSUInteger keyCode, NSString* characters, NSUInteger modifiers) {
            (void)identifier;
            id strongView = weakView;
            if (strongView != nil) MosaicQtSendAccessoryKey(strongView, keyCode, characters, modifiers);
        }];
        objc_setAssociatedObject(self, kMosaicQtKeyboardAccessoryKey, accessory,
                                 OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    }
    return accessory;
}

static void MosaicQtSendCommittedText(id view, NSString* text) {
    NSString* inputKey = objc_getAssociatedObject(view, kMosaicQtInputKeyKey);
    if (inputKey.length == 0 || text.length == 0) return;
    MOSAICGuestInputEvent event = {};
    event.kind = MOSAICGuestInputKindKeyDown;
    event.keyCode = ([text isEqualToString:@"\r"] || [text isEqualToString:@"\n"])
        ? 36u : UINT32_MAX;
    (void)MOSAICSendGuestTypedInputEvent(inputKey, &event, text);
    event.kind = MOSAICGuestInputKindKeyUp;
    (void)MOSAICSendGuestTypedInputEvent(inputKey, &event, text);
}

static void MosaicQtGuestInputViewInsertText(id self, SEL selector, NSString* text) {
    NSNumber* enabled = objc_getAssociatedObject(self, kMosaicQtSoftwareKeyboardEnabledKey);
    if (enabled.boolValue) {
        MosaicQtSendCommittedText(self, text);
        return;
    }
    if (MosaicOriginalGuestInputViewInsertText != NULL)
        ((void (*)(id, SEL, id))MosaicOriginalGuestInputViewInsertText)(self, selector, text);
}

static void MosaicQtSetSoftwareKeyboardEnabled(MosaicGuestConsoleController* controller,
                                               NSString* inputKey,
                                               BOOL enabled) {
    MosaicGuestInputView* view = controller.guestImageView;
    if (view == nil) return;
    objc_setAssociatedObject(view, kMosaicQtSoftwareKeyboardEnabledKey, @(enabled),
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(view, kMosaicQtInputKeyKey, inputKey,
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
    [view reloadInputViews];
    if (enabled) {
        [view becomeFirstResponder];
        [view reloadInputViews];
    } else {
        // Keep the input view first responder for hardware-keyboard callbacks;
        // swapping back to its zero-sized inputView dismisses only software UI.
        [view reloadInputViews];
    }
}

static void MosaicQtOpenHostRequest(MosaicGuestConsoleController* controller,
                                    NSDictionary* request) {
    NSNumber* schema = request[@"schema"];
    NSString* kind = request[@"kind"];
    NSString* rawURL = request[@"url"];
    if (![schema isKindOfClass:NSNumber.class] || schema.integerValue != 1 ||
        ![kind isKindOfClass:NSString.class] || ![rawURL isKindOfClass:NSString.class] ||
        rawURL.length == 0 || rawURL.length > 16 * 1024) return;
    NSURL* url = [NSURL URLWithString:rawURL];
    if (url == nil) return;

    if ([kind isEqualToString:@"document"] || url.isFileURL) {
        UIActivityViewController* activity = [[UIActivityViewController alloc]
            initWithActivityItems:@[url] applicationActivities:nil];
        UIPopoverPresentationController* popover = activity.popoverPresentationController;
        if (popover != nil) {
            popover.sourceView = controller.view;
            popover.sourceRect = CGRectMake(CGRectGetMidX(controller.view.bounds),
                                            CGRectGetMidY(controller.view.bounds), 1, 1);
            popover.permittedArrowDirections = 0;
        }
        UIViewController* presenter = controller.presentedViewController ?: controller;
        [presenter presentViewController:activity animated:YES completion:nil];
        return;
    }

    if (@available(iOS 10.0, *)) {
        [UIApplication.sharedApplication openURL:url options:@{} completionHandler:nil];
    } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [UIApplication.sharedApplication openURL:url];
#pragma clang diagnostic pop
    }
}

static void MosaicQtDrainServiceRequests(MosaicGuestConsoleController* controller,
                                         NSString* inputKey) {
    NSString* appGroup = MOSAICRunnerAppGroupForInputKey(inputKey);
    if (appGroup.length == 0) return;
    NSURL* root = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:appGroup];
    if (root == nil) return;
    NSURL* directory = [[[root URLByAppendingPathComponent:@"MosaicRunner/qt-services"
                                                isDirectory:YES]
        URLByAppendingPathComponent:inputKey isDirectory:YES] URLByStandardizingPath];
    NSArray<NSURL*>* files = [NSFileManager.defaultManager contentsOfDirectoryAtURL:directory
                                                         includingPropertiesForKeys:nil
                                                                            options:0
                                                                              error:nil] ?: @[];
    files = [files sortedArrayUsingComparator:^NSComparisonResult(NSURL* left, NSURL* right) {
        return [left.lastPathComponent compare:right.lastPathComponent];
    }];
    for (NSURL* file in files) {
        if (![file.pathExtension.lowercaseString isEqualToString:@"plist"]) continue;
        NSDictionary* request = [NSDictionary dictionaryWithContentsOfURL:file];
        [NSFileManager.defaultManager removeItemAtURL:file error:nil];
        if ([request isKindOfClass:NSDictionary.class]) MosaicQtOpenHostRequest(controller, request);
    }
}

static void MosaicQtRegisterNotification(NSString* name,
                                         MosaicQtNotificationLease* lease,
                                         dispatch_block_t callback) {
    if (name.length == 0 || lease == nil || callback == nil) return;
    int token = 0;
    const uint32_t status = notify_register_dispatch(name.UTF8String, &token,
        dispatch_get_main_queue(), ^(int) { callback(); });
    if (status == NOTIFY_STATUS_OK) [lease.tokens addObject:@(token)];
}

static void MosaicQtConfigureNotifications(MosaicGuestConsoleController* controller,
                                           NSString* inputKey) {
    MosaicQtNotificationLease* lease = [[MosaicQtNotificationLease alloc] init];
    objc_setAssociatedObject(controller, kMosaicQtNotificationLeaseKey, lease,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    if (inputKey.length == 0) return;

    __weak MosaicGuestConsoleController* weakController = controller;
    MosaicQtRegisterNotification(MosaicQtNotificationName(@"input.show", inputKey), lease, ^{
        MosaicGuestConsoleController* strongController = weakController;
        if (strongController != nil)
            MosaicQtSetSoftwareKeyboardEnabled(strongController, inputKey, YES);
    });
    MosaicQtRegisterNotification(MosaicQtNotificationName(@"input.hide", inputKey), lease, ^{
        MosaicGuestConsoleController* strongController = weakController;
        if (strongController != nil)
            MosaicQtSetSoftwareKeyboardEnabled(strongController, inputKey, NO);
    });
    MosaicQtRegisterNotification(MosaicQtNotificationName(@"service", inputKey), lease, ^{
        MosaicGuestConsoleController* strongController = weakController;
        if (strongController != nil) MosaicQtDrainServiceRequests(strongController, inputKey);
    });
}

@implementation MosaicGuestConsoleController (MosaicQtBridge)

+ (void)load {
    Method originalSetter = class_getInstanceMethod(self, @selector(setGuestInputKey:));
    Method replacementSetter = class_getInstanceMethod(self, @selector(mosaic_qt_setGuestInputKey:));
    if (originalSetter != NULL && replacementSetter != NULL)
        method_exchangeImplementations(originalSetter, replacementSetter);

    Class inputViewClass = MosaicGuestInputView.class;
    Method inputViewMethod = class_getInstanceMethod(inputViewClass, @selector(inputView));
    if (inputViewMethod != NULL) {
        MosaicOriginalGuestInputViewInputView = method_getImplementation(inputViewMethod);
        method_setImplementation(inputViewMethod, (IMP)MosaicQtGuestInputViewInputView);
    }
    Method inputAccessoryViewMethod = class_getInstanceMethod(inputViewClass, @selector(inputAccessoryView));
    if (inputAccessoryViewMethod != NULL) {
        MosaicOriginalGuestInputViewInputAccessoryView = method_getImplementation(inputAccessoryViewMethod);
        method_setImplementation(inputAccessoryViewMethod, (IMP)MosaicQtGuestInputViewInputAccessoryView);
    }
    Method insertTextMethod = class_getInstanceMethod(inputViewClass, @selector(insertText:));
    if (insertTextMethod != NULL) {
        MosaicOriginalGuestInputViewInsertText = method_getImplementation(insertTextMethod);
        method_setImplementation(insertTextMethod, (IMP)MosaicQtGuestInputViewInsertText);
    }
}

- (void)mosaic_qt_setGuestInputKey:(nullable NSString*)inputKey {
    // Calls the original synthesized setter after method_exchangeImplementations.
    [self mosaic_qt_setGuestInputKey:inputKey];
    MosaicQtConfigureNotifications(self, inputKey);
}

@end

NS_ASSUME_NONNULL_END
