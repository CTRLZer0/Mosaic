/*
 * Mosaic — desktop guest launch coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: asynchronous AOT preflight and embedded guest-controller creation.
 * Changelog:
 * - 2026-08-29: enforce the legacy single-guest gate across every presenter.
 * - 2026-08-29: publish the prepared controller to the weak remote-input router.
 * - 2026-08-28: expose isolated-concurrency capability separately from windowing.
 * - 2026-08-28: ensure embedded guests receive an appearance transition after attachment.
 */
#import "MosaicDesktopGuestLaunchCoordinator.h"

#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicRemoteInputRouter.h"
#import "MosaicRuntime.h"

NS_ASSUME_NONNULL_BEGIN

static NSError* MOSAICDesktopLaunchError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.desktop.launch"
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message ?: @"Launch error"}];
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

@implementation MosaicDesktopGuestLaunchCoordinator

+ (instancetype)sharedCoordinator {
    static MosaicDesktopGuestLaunchCoordinator* coordinator;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        coordinator = [[MosaicDesktopGuestLaunchCoordinator alloc] init];
    });
    return coordinator;
}

- (BOOL)supportsConcurrentIsolatedGuests {
    // The C++ lease allocator exists, but MosaicLaunch still consumes the
    // legacy shared runner identity/app-group. Keep this false until the launch,
    // input and frame paths consume the generation-bound lease end-to-end.
    return NO;
}

- (void)prepareControllerForEntry:(MOSAICLibraryEntry*)entry
                       completion:(void (^)(MosaicGuestConsoleController* _Nullable,
                                            NSError* _Nullable))completion {
    if (entry == nil) {
        if (completion) completion(nil, MOSAICDesktopLaunchError(1, @"Applicazione non valida."));
        return;
    }

    // This gate lives here in addition to presentation-specific checks so a
    // second scene (for example the external desktop) cannot bypass the legacy
    // single-runner policy. The remote router is weak and therefore reflects a
    // live controller without becoming its lifecycle owner.
    if (!self.supportsConcurrentIsolatedGuests && MosaicRemoteInputRouter.sharedRouter.hasActiveGuest) {
        if (completion) completion(nil, MOSAICDesktopLaunchError(
            7, @"Un guest Mosaic è già attivo. Il secondo guest verrà abilitato solo con runner slot isolati."));
        return;
    }

    NSURL* bundleURL = [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry];
    NSString* bundlePath = bundleURL.path;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* planError = nil;
        NSDictionary* plan = MOSAICExecutionPlanForBundle(bundlePath, &planError);
        if (plan == nil) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion) completion(nil, planError ?: MOSAICDesktopLaunchError(
                    2, @"Mosaic non ha potuto analizzare il bundle."));
            });
            return;
        }
        NSDictionary* analysis = plan[@"analysis"];
        if (![analysis[@"architectureSupported"] boolValue]) {
            NSString* reason = analysis[@"reason"] ?:
                @"Questa applicazione non contiene una slice ARM64/ARM64e supportata.";
            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion) completion(nil, MOSAICDesktopLaunchError(3, reason));
            });
            return;
        }
        if (![plan[@"provider"] isEqualToString:@"AOT"]) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (completion) completion(nil, MOSAICDesktopLaunchError(
                    4, @"Il dispositivo usa il provider AOT e il piano corrente non è eseguibile."));
            });
            return;
        }

        BOOL needsAOT = [plan[@"requiresPreparation"] boolValue] ||
            ![MOSAICLibraryManager.sharedManager isAOTReady:entry];
        if (needsAOT) {
            NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
            BOOL automatic = [defaults objectForKey:@"MOSAICAutomaticAOT"]
                ? [defaults boolForKey:@"MOSAICAutomaticAOT"] : YES;
            if (!automatic) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (completion) completion(nil, MOSAICDesktopLaunchError(
                        5, @"La preparazione AOT automatica è disattivata."));
                });
                return;
            }
            NSError* aotError = nil;
            if (!MOSAICBuildAOTImage(bundlePath, &aotError)) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (completion) completion(nil, aotError ?: MOSAICDesktopLaunchError(
                        6, @"Preparazione AOT non riuscita."));
                });
                return;
            }
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            // Re-check after asynchronous preparation. Another scene may have
            // acquired the single legacy runner while this bundle was building.
            if (!self.supportsConcurrentIsolatedGuests && MosaicRemoteInputRouter.sharedRouter.hasActiveGuest) {
                if (completion) completion(nil, MOSAICDesktopLaunchError(
                    7, @"Un altro guest ha acquisito il runner durante la preparazione."));
                return;
            }
            MosaicGuestConsoleController* controller = [[MosaicEmbeddedGuestController alloc]
                initWithBundlePath:bundlePath
                           appName:entry.name
                        appVersion:entry.version
                  bundleIdentifier:entry.bundleIdentifier];
            MosaicRemoteInputRouter.sharedRouter.activeGuestController = controller;
            if (completion) completion(controller, nil);
        });
    });
}

@end

NS_ASSUME_NONNULL_END
