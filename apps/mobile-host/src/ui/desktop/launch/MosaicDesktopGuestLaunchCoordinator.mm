/*
 * Mosaic — desktop guest launch coordinator.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: asynchronous AOT preflight and embedded guest-controller creation.
 * Changelog:
 * - 2026-08-29: bind launch acceptance/termination to global resource accounting.
 * - 2026-08-29: feed runner heartbeat telemetry into adaptive resource policy.
 * - 2026-08-29: reserve adaptive runner capacity before asynchronous AOT preparation.
 * - 2026-08-29: track live/prepared guests weakly instead of abusing remote-input focus.
 * - 2026-08-29: gate concurrent guests on strict slot packaging instead of a static flag.
 * - 2026-08-29: publish preparation failures for cross-scene state cleanup.
 * - 2026-08-28: expose isolated-concurrency capability separately from windowing.
 * - 2026-08-28: ensure embedded guests receive an appearance transition after attachment.
 */
#import "MosaicDesktopGuestLaunchCoordinator.h"

#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicRunnerResourceManager.h"
#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRuntime.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICGuestPreparationDidFailNotification =
    @"MOSAICGuestPreparationDidFailNotification";
NSNotificationName const MOSAICGuestDidTerminateNotification =
    @"MOSAICGuestDidTerminateNotification";

static NSError* MOSAICDesktopLaunchError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.desktop.launch"
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message ?: MOSAICL(@"common.launch_error")}];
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

@interface MosaicGuestConsoleController (MosaicRunnerResourcePrivate)
- (void)handleRunnerOutput:(NSString*)output logSessionID:(NSString*)logSessionID;
@end

@interface MosaicEmbeddedGuestController : MosaicGuestConsoleController
@end

@implementation MosaicEmbeddedGuestController

- (void)didMoveToParentViewController:(UIViewController* _Nullable)parent {
    [super didMoveToParentViewController:parent];
    if (parent == nil) return;

    // Install a terminal observer even when the presenter does not need its own
    // callback. Resource accounting and cold-slot recycling must never depend
    // on which UI happens to own the controller.
    if (self.terminationHandler == nil) [self setTerminationHandler:nil];

    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self == nil || self.parentViewController != parent || self.view.window == nil) return;
        [self beginAppearanceTransition:YES animated:NO];
        [self endAppearanceTransition];
    });
}

- (void)setCompletionHandler:(void (^ _Nullable)(MOSAICGuestLaunchResult*))handler {
    __weak __typeof__(self) weakSelf = self;
    [super setCompletionHandler:^(MOSAICGuestLaunchResult* result) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) {
            if (result.remainsRunning && result.inputKey.length > 0) {
                [MOSAICRunnerResourceManager.sharedManager guestController:self
                                                     didStartWithInputKey:result.inputKey];
            } else {
                [MOSAICRunnerResourceManager.sharedManager guestControllerDidTerminate:self];
            }
        }
        if (handler != nil) handler(result);
    }];
}

- (void)setTerminationHandler:(void (^ _Nullable)(MOSAICGuestLaunchResult*))handler {
    __weak __typeof__(self) weakSelf = self;
    [super setTerminationHandler:^(MOSAICGuestLaunchResult* result) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) {
            [MOSAICRunnerResourceManager.sharedManager guestControllerDidTerminate:self];
            [NSNotificationCenter.defaultCenter
                postNotificationName:MOSAICGuestDidTerminateNotification
                              object:self
                            userInfo:@{ @"result": result }];
        }
        if (handler != nil) handler(result);
    }];
}

- (void)handleRunnerOutput:(NSString*)output logSessionID:(NSString*)logSessionID {
    for (NSString* line in [output componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet]) {
        if (line.length > 0) {
            [MOSAICRunnerResourceManager.sharedManager noteRunnerOutputLine:line
                                                         fromGuestController:self];
        }
    }
    [super handleRunnerOutput:output logSessionID:logSessionID];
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
    if (self != nil) _preparedControllers = [NSHashTable weakObjectsHashTable];
    return self;
}

- (BOOL)supportsConcurrentIsolatedGuests {
    return MOSAICRunnerSlotCoordinator.sharedCoordinator.isStrictSlotPackagingAvailable;
}

- (void)prepareControllerForEntry:(MOSAICLibraryEntry*)entry
                       completion:(void (^)(MosaicGuestConsoleController* _Nullable,
                                            NSError* _Nullable))completion {
    [self prepareControllerForEntry:entry arguments:@[] completion:completion];
}

- (void)prepareControllerForEntry:(MOSAICLibraryEntry*)entry
                         arguments:(NSArray<NSString*>*)arguments
                        completion:(void (^)(MosaicGuestConsoleController* _Nullable,
                                             NSError* _Nullable))completion {
    if (entry == nil) {
        MOSAICFinishGuestPreparation(nil, nil,
            MOSAICDesktopLaunchError(1, @"Applicazione non valida."), completion);
        return;
    }

    MOSAICRunnerResourceManager* resources = MOSAICRunnerResourceManager.sharedManager;
    NSError* admissionError = nil;
    NSString* appKey = entry.entryID.length > 0 ? entry.entryID :
        (entry.bundleIdentifier.length > 0 ? entry.bundleIdentifier : entry.name);
    MOSAICRunnerResourceReservation* reservation =
        [resources reserveGuestForAppKey:appKey error:&admissionError];
    if (reservation == nil) {
        MOSAICFinishGuestPreparation(entry, nil, admissionError ?: MOSAICDesktopLaunchError(
            7, @"Nessuna capacità runner disponibile."), completion);
        return;
    }

    void (^fail)(NSError*) = ^(NSError* error) {
        [resources cancelReservation:reservation];
        MOSAICFinishGuestPreparation(entry, nil, error, completion);
    };

    NSString* bundlePath = [MOSAICLibraryManager.sharedManager bundleURLForEntry:entry].path;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* planError = nil;
        NSDictionary* plan = MOSAICExecutionPlanForBundle(bundlePath, &planError);
        if (plan == nil) {
            fail(planError ?: MOSAICDesktopLaunchError(
                2, @"Mosaic non ha potuto analizzare il bundle."));
            return;
        }

        NSDictionary* analysis = plan[@"analysis"];
        if (![analysis[@"architectureSupported"] boolValue]) {
            NSString* reason = analysis[@"reason"] ?:
                @"Questa applicazione non contiene una slice ARM64/ARM64e supportata.";
            fail(MOSAICDesktopLaunchError(3, reason));
            return;
        }
        if (![plan[@"provider"] isEqualToString:@"AOT"]) {
            fail(MOSAICDesktopLaunchError(
                4, @"Il dispositivo usa il provider AOT e il piano corrente non è eseguibile."));
            return;
        }

        const BOOL nativeMobileRuntime = [plan[@"nativeMobileRuntime"] boolValue];
        BOOL needsAOT = !nativeMobileRuntime &&
            ([plan[@"requiresPreparation"] boolValue] ||
             ![MOSAICLibraryManager.sharedManager isAOTReady:entry]);
        if (needsAOT) {
            NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
            BOOL automatic = [defaults objectForKey:@"MOSAICAutomaticAOT"]
                ? [defaults boolForKey:@"MOSAICAutomaticAOT"] : YES;
            if (!automatic) {
                fail(MOSAICDesktopLaunchError(
                    5, @"La preparazione AOT automatica è disattivata."));
                return;
            }
            NSError* aotError = nil;
            if (!MOSAICBuildAOTImage(bundlePath, &aotError)) {
                fail(aotError ?: MOSAICDesktopLaunchError(6, @"Preparazione AOT non riuscita."));
                return;
            }
        }

        dispatch_async(dispatch_get_main_queue(), ^{
            MosaicGuestConsoleController* controller = [[MosaicEmbeddedGuestController alloc]
                initWithBundlePath:bundlePath
                           appName:entry.name
                        appVersion:entry.version
                  bundleIdentifier:entry.bundleIdentifier];
            controller.launchArguments = [arguments copy] ?: @[];
            [self.preparedControllers addObject:controller];
            [resources attachReservation:reservation toController:controller];
            MOSAICFinishGuestPreparation(entry, controller, nil, completion);
        });
    });
}

@end

NS_ASSUME_NONNULL_END
