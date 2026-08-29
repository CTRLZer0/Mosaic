/*
 * Mosaic — desktop guest launch coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: asynchronous AOT preflight and embedded guest-controller creation.
 * Changelog:
 * - 2026-08-29: track live/prepared guests weakly instead of abusing remote-input focus.
 * - 2026-08-29: gate concurrent guests on strict slot packaging instead of a static flag.
 * - 2026-08-29: publish preparation failures for cross-scene state cleanup.
 * - 2026-08-29: enforce the legacy single-guest gate across every presenter.
 * - 2026-08-28: expose isolated-concurrency capability separately from windowing.
 * - 2026-08-28: ensure embedded guests receive an appearance transition after attachment.
 */
#import "MosaicDesktopGuestLaunchCoordinator.h"

#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRuntime.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICGuestPreparationDidFailNotification =
    @"MOSAICGuestPreparationDidFailNotification";

static NSError* MOSAICDesktopLaunchError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.desktop.launch"
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message ?: @"Launch error"}];
}

static void MOSAICFinishGuestPreparation(MOSAICLibraryEntry* _Nullable entry,
                                         MosaicGuestConsoleController* _Nullable controller,
                                         NSError* _Nullable error,
                                         void (^ _Nullable completion)(MosaicGuestConsoleController* _Nullable,
                                                                       NSError* _Nullable)) {
    void (^finish)(void) = ^{
        if (error != nil && entry != nil) {
            [NSNotificationCenter.defaultCenter
                postNotificationName:MOSAICGuestPreparationDidFailNotification
                              object:entry
                            userInfo:@{ @"error": error }];
        }
        if (completion != nil) completion(controller, error);
    };
    if (NSThread.isMainThread) finish();
    else dispatch_async(dispatch_get_main_queue(), finish);
}

@interface MosaicEmbeddedGuestController : MosaicGuestConsoleController
@end

@implementation MosaicEmbeddedGuestController
- (void)didMoveToParentViewController:(UIViewController*)parent {
    [super didMoveToParentViewController:parent];
    if (parent == nil) return;
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil || self.parentViewController != parent || self.view.window == nil) return;
        [self beginAppearanceTransition:YES animated:NO];
        [self endAppearanceTransition];
    });
}
@end

@interface MosaicDesktopGuestLaunchCoordinator ()
@property(nonatomic, strong) NSHashTable<MosaicGuestConsoleController*>* preparedControllers;
@end

@implementation MosaicDesktopGuestLaunchCoordinator

+ (instancetype)sharedCoordinator {
    static MosaicDesktopGuestLaunchCoordinator* coordinator;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ coordinator = [[self alloc] init]; });
    return coordinator;
}

- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _preparedControllers = [NSHashTable weakObjectsHashTable];
    }
    return self;
}

- (BOOL)hasPreparedGuest {
    NSAssert(NSThread.isMainThread, @"Guest presenter registry is main-thread owned.");
    return self.preparedControllers.allObjects.count > 0;
}

- (BOOL)supportsConcurrentIsolatedGuests {
    // Concurrency is a runtime packaging capability, not a UI feature flag.
    // MosaicLaunch, input, frames and lifecycle are generation-bound; keep the
    // multi-guest path closed unless the installed host can resolve all four
    // distinct appex identities and all four private runner app-groups.
    return MOSAICRunnerSlotCoordinator.sharedCoordinator.isStrictSlotPackagingAvailable;
}

- (void)prepareControllerForEntry:(MOSAICLibraryEntry*)entry
                       completion:(void (^)(MosaicGuestConsoleController* _Nullable,
                                            NSError* _Nullable))completion {
    if (entry == nil) {
        MOSAICFinishGuestPreparation(nil, nil,
            MOSAICDesktopLaunchError(1, @"Applicazione non valida."), completion);
        return;
    }

    // Fail closed on development/legacy packages that do not contain the four
    // independently entitled runner identities. This registry tracks actual
    // presenter-owned controllers, not whichever guest happens to own remote
    // phone input at this instant.
    if (!self.supportsConcurrentIsolatedGuests && [self hasPreparedGuest]) {
        MOSAICFinishGuestPreparation(entry, nil, MOSAICDesktopLaunchError(
            7, @"Un guest Mosaic è già attivo. Questa build non contiene ancora tutte le runner slot isolate richieste per avviare un secondo guest."), completion);
        return;
    }

    NSString* bundlePath = [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry].path;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* planError = nil;
        NSDictionary* plan = MOSAICExecutionPlanForBundle(bundlePath, &planError);
        if (plan == nil) {
            MOSAICFinishGuestPreparation(entry, nil, planError ?: MOSAICDesktopLaunchError(
                2, @"Mosaic non ha potuto analizzare il bundle."), completion);
            return;
        }

        NSDictionary* analysis = plan[@"analysis"];
        if (![analysis[@"architectureSupported"] boolValue]) {
            NSString* reason = analysis[@"reason"] ?:
                @"Questa applicazione non contiene una slice ARM64/ARM64e supportata.";
            MOSAICFinishGuestPreparation(entry, nil, MOSAICDesktopLaunchError(3, reason), completion);
            return;
        }
        if (![plan[@"provider"] isEqualToString:@"AOT"]) {
            MOSAICFinishGuestPreparation(entry, nil, MOSAICDesktopLaunchError(
                4, @"Il dispositivo usa il provider AOT e il piano corrente non è eseguibile."), completion);
            return;
        }

        BOOL needsAOT = [plan[@"requiresPreparation"] boolValue] ||
            ![MOSAICLibraryManager.sharedManager isAOTReady:entry];
        if (needsAOT) {
            NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
            BOOL automatic = [defaults objectForKey:@"MOSAICAutomaticAOT"]
                ? [defaults boolForKey:@"MOSAICAutomaticAOT"] : YES;
            if (!automatic) {
                MOSAICFinishGuestPreparation(entry, nil, MOSAICDesktopLaunchError(
                    5, @"La preparazione AOT automatica è disattivata."), completion);
                return;
            }
            NSError* aotError = nil;
            if (!MOSAICBuildAOTImage(bundlePath, &aotError)) {
                MOSAICFinishGuestPreparation(entry, nil, aotError ?: MOSAICDesktopLaunchError(
                    6, @"Preparazione AOT non riuscita."), completion);
                return;
            }
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            // Re-check after asynchronous preparation to close the race between
            // two scenes when strict slot packaging is unavailable.
            if (!self.supportsConcurrentIsolatedGuests && [self hasPreparedGuest]) {
                MOSAICFinishGuestPreparation(entry, nil, MOSAICDesktopLaunchError(
                    7, @"Un altro guest ha acquisito il runner durante la preparazione."), completion);
                return;
            }
            MosaicGuestConsoleController* controller = [[MosaicEmbeddedGuestController alloc]
                initWithBundlePath:bundlePath
                           appName:entry.name
                        appVersion:entry.version
                  bundleIdentifier:entry.bundleIdentifier];
            [self.preparedControllers addObject:controller];
            MOSAICFinishGuestPreparation(entry, controller, nil, completion);
        });
    });
}

@end

NS_ASSUME_NONNULL_END