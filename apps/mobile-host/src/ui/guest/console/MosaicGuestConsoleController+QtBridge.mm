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
#import "MosaicBrowserService.h"
#import "MosaicControlPlaneIO.h"
#import "MosaicInputTransport.h"
#import "MosaicKeyboardAccessoryView.h"
#import "MosaicKeyboardPreferences.h"
#import "MosaicRunnerTransport.h"
#import "MosaicVFSFilePickerController.h"
#import "MosaicVirtualFileSystem.h"

#import <objc/runtime.h>
#import <notify.h>

NS_ASSUME_NONNULL_BEGIN

static const void* kMosaicQtNotificationLeaseKey = &kMosaicQtNotificationLeaseKey;
static const void* kMosaicQtSoftwareKeyboardEnabledKey = &kMosaicQtSoftwareKeyboardEnabledKey;
static const void* kMosaicQtInputKeyKey = &kMosaicQtInputKeyKey;
static const void* kMosaicQtKeyboardAccessoryKey = &kMosaicQtKeyboardAccessoryKey;
static const void* kMosaicQtActiveFileDialogKey = &kMosaicQtActiveFileDialogKey;
static const void* kMosaicQtActiveFileDialogRequestKey = &kMosaicQtActiveFileDialogRequestKey;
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

static NSString* _Nullable MosaicQtNotificationName(NSString* channel, NSString* inputKey) {
    if (channel.length == 0 || inputKey.length == 0) return nil;
    return [NSString stringWithFormat:@"dev.mosaic.qt.%@.%@", channel, inputKey];
}

static UIView* _Nullable MosaicQtGuestInputViewInputView(id self, SEL selector) {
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

static void MosaicQtWriteFileDialogResponse(NSURL* directory,
                                            NSString* requestID,
                                            NSArray<NSString*>* paths,
                                            BOOL accepted) {
    if (directory == nil || !MOSAICControlTokenIsSafe(requestID)) return;
    NSDictionary* response = @{
        @"schema" : @1,
        @"requestID" : requestID,
        @"accepted" : @(accepted),
        @"paths" : paths ?: @[],
    };
    NSString* fileName = [requestID stringByAppendingString:@".response.plist"];
    (void)MOSAICWriteControlPlist(directory, fileName, response, 1024 * 1024);
}

static NSString* MosaicQtVFSInitialPath(NSString* rawPath) {
    MosaicVirtualFileSystem* fileSystem = MosaicVirtualFileSystem.sharedFileSystem;
    NSString* path = rawPath.length > 0 ? rawPath : @"/Files";
    if ([path hasPrefix:@"file://"]) {
        NSURL* url = [NSURL URLWithString:path];
        NSString* mapped = url.isFileURL ? [fileSystem virtualPathForBackingURL:url] : nil;
        if (mapped.length > 0) path = mapped;
    }
    MosaicVFSNode* node = [fileSystem nodeAtVirtualPath:path error:nil];
    if (node != nil && !node.isDirectory) path = path.stringByDeletingLastPathComponent;
    node = [fileSystem nodeAtVirtualPath:path error:nil];
    return node.isDirectory ? path : @"/Files";
}

static MosaicVFSFilePickerMode MosaicQtVFSFilePickerMode(NSString* mode) {
    if ([mode isEqualToString:@"open-files"]) return MosaicVFSFilePickerModeOpenFiles;
    if ([mode isEqualToString:@"directory"]) return MosaicVFSFilePickerModeSelectDirectory;
    if ([mode isEqualToString:@"save-file"]) return MosaicVFSFilePickerModeSaveFile;
    return MosaicVFSFilePickerModeOpenFile;
}

static void MosaicQtPresentFileDialog(MosaicGuestConsoleController* controller,
                                      NSDictionary* request,
                                      NSURL* serviceDirectory) {
    NSString* requestID = [request[@"requestID"] isKindOfClass:NSString.class] ? request[@"requestID"] : nil;
    NSString* mode = [request[@"mode"] isKindOfClass:NSString.class] ? request[@"mode"] : @"open-file";
    if (!MOSAICControlTokenIsSafe(requestID)) return;

    UINavigationController* previous = objc_getAssociatedObject(controller, kMosaicQtActiveFileDialogKey);
    NSString* previousRequestID = objc_getAssociatedObject(controller, kMosaicQtActiveFileDialogRequestKey);
    if (previous != nil) {
        [previous dismissViewControllerAnimated:NO completion:nil];
        if (previousRequestID.length > 0)
            MosaicQtWriteFileDialogResponse(serviceDirectory, previousRequestID, @[], NO);
    }

    NSString* title = [request[@"title"] isKindOfClass:NSString.class] ? request[@"title"] : nil;
    NSString* directory = [request[@"directory"] isKindOfClass:NSString.class] ? request[@"directory"] : @"/Files";
    NSString* suggestedName = [request[@"suggestedName"] isKindOfClass:NSString.class] ? request[@"suggestedName"] : nil;
    NSArray* rawNameFilters = [request[@"nameFilters"] isKindOfClass:NSArray.class] ? request[@"nameFilters"] : @[];
    if ([title lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 4096 ||
        [directory lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 64 * 1024 ||
        [suggestedName lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 4096 || rawNameFilters.count > 128) return;
    NSMutableArray<NSString*>* validatedNameFilters = [NSMutableArray arrayWithCapacity:rawNameFilters.count];
    for (id filter in rawNameFilters) {
        if (![filter isKindOfClass:NSString.class] ||
            [(NSString*)filter lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > 4096) return;
        [validatedNameFilters addObject:(NSString*)filter];
    }
    NSArray<NSString*>* nameFilters = validatedNameFilters;

    __weak MosaicGuestConsoleController* weakController = controller;
    __block UINavigationController* navigation = nil;
    MosaicVFSFilePickerController* picker = [[MosaicVFSFilePickerController alloc]
        initWithFileSystem:MosaicVirtualFileSystem.sharedFileSystem
               currentPath:MosaicQtVFSInitialPath(directory)
                      mode:MosaicQtVFSFilePickerMode(mode)
                     title:title
             suggestedName:suggestedName
               nameFilters:nameFilters
                completion:^(NSArray<NSString*>* paths, BOOL accepted) {
                    MosaicQtWriteFileDialogResponse(serviceDirectory, requestID, paths, accepted);
                    MosaicGuestConsoleController* strongController = weakController;
                    if (strongController != nil) {
                        objc_setAssociatedObject(strongController, kMosaicQtActiveFileDialogKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
                        objc_setAssociatedObject(strongController, kMosaicQtActiveFileDialogRequestKey, nil, OBJC_ASSOCIATION_COPY_NONATOMIC);
                    }
                }];
    navigation = [[UINavigationController alloc] initWithRootViewController:picker];
    navigation.modalPresentationStyle = UIModalPresentationPageSheet;
    navigation.preferredContentSize = CGSizeMake(820, 680);
    if (@available(iOS 15.0, *)) {
        UISheetPresentationController* sheet = navigation.sheetPresentationController;
        sheet.detents = @[UISheetPresentationControllerDetent.largeDetent];
        sheet.prefersGrabberVisible = YES;
        sheet.prefersScrollingExpandsWhenScrolledToEdge = NO;
    }
    objc_setAssociatedObject(controller, kMosaicQtActiveFileDialogKey, navigation, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(controller, kMosaicQtActiveFileDialogRequestKey, requestID, OBJC_ASSOCIATION_COPY_NONATOMIC);

    UIViewController* presenter = controller;
    while (presenter.presentedViewController != nil && !presenter.presentedViewController.isBeingDismissed)
        presenter = presenter.presentedViewController;
    [presenter presentViewController:navigation animated:YES completion:nil];
}

static void MosaicQtCancelFileDialog(MosaicGuestConsoleController* controller,
                                     NSDictionary* request,
                                     NSURL* serviceDirectory) {
    NSString* target = [request[@"targetRequestID"] isKindOfClass:NSString.class] ? request[@"targetRequestID"] : nil;
    NSString* active = objc_getAssociatedObject(controller, kMosaicQtActiveFileDialogRequestKey);
    if (target == nil || !MOSAICControlTokenIsSafe(target) || ![active isEqualToString:target]) return;
    UINavigationController* navigation = objc_getAssociatedObject(controller, kMosaicQtActiveFileDialogKey);
    [navigation dismissViewControllerAnimated:YES completion:nil];
    MosaicQtWriteFileDialogResponse(serviceDirectory, target, @[], NO);
    objc_setAssociatedObject(controller, kMosaicQtActiveFileDialogKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    objc_setAssociatedObject(controller, kMosaicQtActiveFileDialogRequestKey, nil, OBJC_ASSOCIATION_COPY_NONATOMIC);
}

static void MosaicQtOpenHostRequest(MosaicGuestConsoleController* controller,
                                    NSDictionary* request,
                                    NSURL* serviceDirectory) {
    NSNumber* schema = request[@"schema"];
    NSString* kind = request[@"kind"];
    if (![schema isKindOfClass:NSNumber.class] || schema.integerValue != 1 ||
        ![kind isKindOfClass:NSString.class]) return;
    if ([kind isEqualToString:@"file-dialog"]) {
        MosaicQtPresentFileDialog(controller, request, serviceDirectory);
        return;
    }
    if ([kind isEqualToString:@"file-dialog-cancel"]) {
        MosaicQtCancelFileDialog(controller, request, serviceDirectory);
        return;
    }
    NSString* rawURL = request[@"url"];
    if (![rawURL isKindOfClass:NSString.class] || rawURL.length == 0 || rawURL.length > 16 * 1024) return;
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

    [MosaicBrowserService.sharedService openURL:url fromPresenter:controller];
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
    NSDirectoryEnumerator<NSURL*>* enumerator = [NSFileManager.defaultManager enumeratorAtURL:directory
        includingPropertiesForKeys:nil
        options:(NSDirectoryEnumerationSkipsHiddenFiles | NSDirectoryEnumerationSkipsSubdirectoryDescendants)
        errorHandler:nil];
    NSMutableArray<NSURL*>* files = [NSMutableArray array];
    for (NSURL* file in enumerator) {
        if (files.count >= 128) break;
        if ([file.pathExtension.lowercaseString isEqualToString:@"plist"] &&
            MOSAICControlFileNameIsSafe(file.lastPathComponent)) [files addObject:file];
    }
    [files sortUsingComparator:^NSComparisonResult(NSURL* left, NSURL* right) {
        return [left.lastPathComponent compare:right.lastPathComponent];
    }];
    NSUInteger processed = 0;
    for (NSURL* file in files) {
        if (processed++ >= 64) break;
        NSDictionary* request = MOSAICReadControlPlist(directory, file.lastPathComponent, 1024 * 1024);
        [NSFileManager.defaultManager removeItemAtURL:file error:nil];
        if (request != nil) MosaicQtOpenHostRequest(controller, request, directory);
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
