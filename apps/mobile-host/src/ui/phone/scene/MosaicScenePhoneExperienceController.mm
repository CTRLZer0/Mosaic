/*
 * Mosaic — scene-owned iPhone experience.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: phone-local guest admission, lifecycle cleanup and scene-owned LRU focus.
 * Changelog:
 * - 2026-08-29: complete single-local-guest policy over the global four-slot pool.
 */
#import "MosaicScenePhoneExperienceController.h"

#import "MosaicDesktopGuestLaunchCoordinator.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicGuestConsoleController+Lifecycle.h"
#import "MosaicLibrary.h"
#import "MosaicRunnerResourceManager.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicPhoneGuestPrefix = @"guest.";

/// Typed redeclaration of the base phone shell's internal presentation state.
/// The storage remains owned by MosaicPhoneController; this layer only adds
/// scene-safe runner policy and terminal cleanup.
@interface MosaicPhoneController (MosaicSceneRunnerHooks)
@property(nonatomic, strong, nullable) MosaicGuestConsoleController* activeGuestController;
@property(nonatomic, strong, nullable) MOSAICLibraryEntry* activeGuestEntry;
@property(nonatomic, strong) NSMutableDictionary<NSString*, UIViewController*>* surfaceControllers;
@property(nonatomic, copy) NSString* activeSurfaceIdentifier;
- (void)launchEntry:(MOSAICLibraryEntry*)entry;
- (void)displayController:(UIViewController*)controller
               identifier:(NSString*)identifier
                    title:(NSString*)title;
- (void)showHomeAnimated:(BOOL)animated;
@end

@interface MosaicScenePhoneExperienceController ()
@property(nonatomic, copy, nullable) NSString* runnerFocusOwnerKey;
@property(nonatomic, strong, nullable) MOSAICLibraryEntry* pendingReplacementEntry;
@end

@implementation MosaicScenePhoneExperienceController

- (void)viewDidLoad {
    [super viewDidLoad];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(mosaicGuestDidTerminate:)
                                               name:MOSAICGuestDidTerminateNotification
                                             object:nil];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    NSString* owner = self.runnerFocusOwnerKey;
    if (owner.length > 0) {
        [MOSAICRunnerResourceManager.sharedManager noteFocusForGuestController:nil ownerKey:owner];
    }
}

- (NSString*)mosaicRunnerFocusOwnerKey {
    if (self.runnerFocusOwnerKey.length > 0) return self.runnerFocusOwnerKey;
    NSString* sceneID = self.view.window.windowScene.session.persistentIdentifier;
    if (sceneID.length > 0) {
        self.runnerFocusOwnerKey = [@"phone.scene." stringByAppendingString:sceneID];
    } else {
        self.runnerFocusOwnerKey = [@"phone.controller." stringByAppendingString:NSUUID.UUID.UUIDString.lowercaseString];
    }
    return self.runnerFocusOwnerKey;
}

- (void)mosaicPublishPhoneFocus:(nullable MosaicGuestConsoleController*)controller {
    [MOSAICRunnerResourceManager.sharedManager
        noteFocusForGuestController:controller ownerKey:[self mosaicRunnerFocusOwnerKey]];
}

- (void)launchEntry:(MOSAICLibraryEntry*)entry {
    if (entry == nil) return;
    MosaicGuestConsoleController* active = self.activeGuestController;
    MOSAICLibraryEntry* activeEntry = self.activeGuestEntry;
    if (active == nil || [activeEntry.entryID isEqualToString:entry.entryID]) {
        [super launchEntry:entry];
        return;
    }

    // The global pool may have free isolated slots, but the compact phone stage
    // intentionally owns one local guest until its switcher becomes truly
    // multi-guest. Never overwrite activeGuestController merely because the
    // desktop runtime supports concurrency.
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:MOSAICL(@"ui.scene_phone_experience_controller.application_already_active")
                         message:[NSString stringWithFormat:
            @"Su iPhone Mosaic mantiene una sola applicazione macOS locale alla volta. %@ può continuare a vivere su altre scene o display; per aprire %@ qui puoi terminare il guest locale corrente.",
            activeEntry.name ?: @"Il guest corrente", entry.name ?: @"questa app"]
                  preferredStyle:UIAlertControllerStyleAlert];
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.cancel") style:UIAlertActionStyleCancel handler:nil]];
    __weak __typeof__(self) weakSelf = self;
    [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"ui.scene_phone_experience_controller.terminate_and_open")
                                             style:UIAlertActionStyleDestructive
                                           handler:^(__kindof UIAlertAction* action) {
        (void)action;
        __strong __typeof__(weakSelf) self = weakSelf;
        MosaicGuestConsoleController* current = self.activeGuestController;
        if (self == nil || current == nil) return;
        BOOL accepted = [current requestGuestProcessTerminationWithReason:
            @"Sostituzione del guest locale richiesta dall'utente su iPhone."];
        if (accepted) {
            self.pendingReplacementEntry = entry;
            return;
        }
        UIAlertController* unavailable = [UIAlertController
            alertControllerWithTitle:MOSAICL(@"ui.scene_phone_experience_controller.guest_cannot_be_terminated_yet")
                             message:MOSAICL(@"ui.scene_phone_experience_controller.the_runner_generation_has_not_been_accepted_ye")
                      preferredStyle:UIAlertControllerStyleAlert];
        [unavailable addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:unavailable animated:YES completion:nil];
    }]];
    [self presentViewController:alert animated:YES completion:nil];
}

- (void)displayController:(UIViewController*)controller
               identifier:(NSString*)identifier
                    title:(NSString*)title {
    [super displayController:controller identifier:identifier title:title];
    MosaicGuestConsoleController* guest = [controller isKindOfClass:MosaicGuestConsoleController.class]
        ? (MosaicGuestConsoleController*)controller : nil;
    [self mosaicPublishPhoneFocus:guest];
}

- (void)showHomeAnimated:(BOOL)animated {
    [super showHomeAnimated:animated];
    [self mosaicPublishPhoneFocus:nil];
}

- (void)mosaicGuestDidTerminate:(NSNotification*)notification {
    MosaicGuestConsoleController* controller =
        [notification.object isKindOfClass:MosaicGuestConsoleController.class]
            ? (MosaicGuestConsoleController*)notification.object : nil;
    if (controller == nil || controller != self.activeGuestController) return;

    NSString* entryID = self.activeGuestEntry.entryID ?: @"";
    NSString* identifier = entryID.length > 0
        ? [kMosaicPhoneGuestPrefix stringByAppendingString:entryID] : @"";

    [self mosaicPublishPhoneFocus:nil];
    controller.completionHandler = nil;
    controller.terminationHandler = nil;
    [controller willMoveToParentViewController:nil];
    [controller.view removeFromSuperview];
    [controller removeFromParentViewController];
    if (identifier.length > 0 && self.surfaceControllers[identifier] == controller) {
        [self.surfaceControllers removeObjectForKey:identifier];
    }
    self.activeGuestController = nil;
    self.activeGuestEntry = nil;

    BOOL wasVisible = identifier.length > 0 && [self.activeSurfaceIdentifier isEqualToString:identifier];
    if (wasVisible) [self showHomeAnimated:YES];

    MOSAICLibraryEntry* replacement = self.pendingReplacementEntry;
    self.pendingReplacementEntry = nil;
    if (replacement != nil) {
        dispatch_async(dispatch_get_main_queue(), ^{ [self launchEntry:replacement]; });
    }
}

@end

NS_ASSUME_NONNULL_END
