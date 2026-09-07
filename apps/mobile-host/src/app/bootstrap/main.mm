/*
 * Mosaic — mobile application entry point.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: scene bootstrap, external document routing and Mosaic deep links.
 * Changelog:
 * - 2026-08-30: expose packaging-verified WebGPU facade readiness before Mach-O patching.
 * - 2026-08-30: synchronize active ABI compatibility data into isolated runner slots.
 * - 2026-08-29: expose the shared active compatibility-pack directory before runtime bootstrap.
 * - 2026-08-29: initialize the official toolchain source before onboarding.
 * - 2026-08-29: register toolchain BG refresh from application launch lifecycle.
 * - 2026-08-29: refresh due toolchain sources on foreground and schedule BGAppRefresh.
 * - 2026-08-29: preserve diagnostics startup while adding profile-aware toolchain onboarding.
 * - 2026-08-29: make curl/bootstrap catalog checks silent and non-blocking.
 * - 2026-08-30: arm in-process libc exit interposers before UIApplicationMain.
 * - 2026-08-29: start persistent Mosaic host diagnostics before UIApplicationMain.
 * - 2026-08-29: preserve delayed automation capture after guest first-expose hand-off.
 * - 2026-08-29: use scene-owned runner lifecycle presenters on both iPhone and iPad.
 * - 2026-08-29: use the scene-owned desktop lifecycle presenter on iPad.
 * - 2026-08-29: make the snapshot-backed phone experience the primary iPhone presenter.
 * - 2026-08-29: install the phone external-display scene accessory coordinator.
 * - 2026-08-29: select dedicated iPhone or iPad presentation shells at scene creation.
 * - 2026-08-28: make the workspace experience layer the root desktop presenter.
 * - 2026-08-28: install desktop-level three-finger fullscreen app switching.
 * - 2026-08-28: let desktop chrome own the integrated Liquid Glass account control.
 * - 2026-08-28: register built-in account provider adapters at bootstrap.
 * - 2026-08-28: make the desktop shell the primary mobile presentation surface.
 * - 2026-08-28: route mosaic://launch shortcuts to installed applications.
 */
#import <UIKit/UIKit.h>

#include <stdlib.h>

#import "MosaicBuiltInAccountProviders.h"
#import "MosaicClipboardHistory.h"
#import "MosaicCompatibilityResourceSync.h"
#import "MosaicCompactStorageDeviceProbe.h"
#import "MosaicDiagnosticsManager.h"
#import "MosaicEmbeddedExit.h"
#import "MosaicExternalDisplayCoordinator.h"
#import "MosaicLogManager.h"
#import "MosaicLocalizationUI.h"
#import "MosaicMobileHostController.h"
#import "MosaicBuiltinPresentationThemes.h"
#import "MosaicPresentationThemeRegistry.h"
#import "MosaicPhoneController.h"
#import "MosaicRuntimeUpdateService.h"
#import "MosaicSceneDesktopExperienceController.h"
#import "MosaicScenePhoneExperienceController.h"
#import "MosaicSystemTerminalController.h"
#import "MosaicStartupSetupController.h"
#import "MosaicToolchainManager.h"
#import "MosaicVirtualFileSystem.h"
#import "MosaicToolchainRefreshScheduler.h"
#if defined(MOSAIC_ENABLE_XEC_BENCHMARK) && MOSAIC_ENABLE_XEC_BENCHMARK
#import "MosaicXECDeviceBenchmark.h"
#endif

static void MosaicConfigureCompatibilityPackEnvironment(void) {
    NSURL* rootURL = MOSAICCompatibilityPackActivationRootURL();
    [NSFileManager.defaultManager createDirectoryAtURL:rootURL
                            withIntermediateDirectories:YES attributes:nil error:nil];
    const char* path = rootURL.path.fileSystemRepresentation;
    if (path != nullptr && path[0] != '\0') setenv("MOSAIC_SUPPORT_PACK_DIR", path, 1);
}

static void MosaicConfigurePackagedGraphicsEnvironment(void) {
    id value = NSBundle.mainBundle.infoDictionary[@"MosaicWebGPUFacadeReady"];
    const BOOL webGPUReady =
        [value respondsToSelector:@selector(boolValue)] && [value boolValue];
    if (webGPUReady) {
        setenv("MOSAIC_WEBGPU_FACADE_READY", "1", 1);
    } else {
        unsetenv("MOSAIC_WEBGPU_FACADE_READY");
    }
}

@interface MosaicMobileSceneDelegate : UIResponder <UIApplicationDelegate, UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow* mainWindow;
@property(nonatomic, assign) BOOL automationScheduled;
@property(nonatomic, assign) BOOL toolchainSyncInFlight;
@property(nonatomic, assign) BOOL onboardingScheduled;
@property(nonatomic, strong, nullable) id<MosaicPresentationThemeProvider> activeThemeProvider;
@property(nonatomic, strong) MosaicSystemTerminalController* terminalAutomationController;
@end

@implementation MosaicMobileSceneDelegate

- (BOOL)application:(UIApplication*)application
    didFinishLaunchingWithOptions:(NSDictionary<UIApplicationLaunchOptionsKey, id>*)launchOptions {
    (void)application;
    (void)launchOptions;
    MOSAICInstallLiveLocalizationRefresh();
    (void)MosaicClipboardHistory.sharedHistory;
    (void)MosaicVirtualFileSystem.sharedFileSystem;
    MosaicRegisterBuiltinPresentationThemes();
    [MosaicToolchainRefreshScheduler registerScheduler];
    mosaic_embedded_exit_install();
    NSURL* documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL* automation = [documents URLByAppendingPathComponent:@"Automation" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:automation
                           withIntermediateDirectories:YES attributes:nil error:nil];
    NSURL* faultLog = [automation URLByAppendingPathComponent:@"command-fault.log"];
    if (faultLog.path.length > 0) {
        setenv("MOSAIC_COMMAND_FAULT_LOG", faultLog.path.fileSystemRepresentation, 1);
    }
    // Native runtime providers are embedded and signed with the host bundle.
    // iOS rejects dlopen of downloaded dylibs from Application Support, so the
    // runtime adapter uses this signed bundle location as its execution path.
    NSURL* providerRoot = [NSBundle.mainBundle.bundleURL
        URLByAppendingPathComponent:@"Mosaic/RuntimeProviders" isDirectory:YES];
    if (providerRoot.path.length > 0) {
        setenv("MOSAIC_RUNTIME_PROVIDER_BUNDLE_ROOT", providerRoot.path.fileSystemRepresentation, 1);
    }
    // RuntimeUpdateService rebuilds the flattened active compatibility view as
    // part of toolchain-manager initialization. Replicate the data-only ABI
    // catalog immediately afterwards so every runner identity sees the exact
    // same compatibility generation.
    (void)MosaicToolchainManager.sharedManager;
    MOSAICSyncRunnerCompatibilityResources();
    return YES;
}

- (void)captureAutomationScreenshot {
    if (self.mainWindow == nil || !self.mainWindow.windowScene) return;
    NSURL* documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL* directory = [documents URLByAppendingPathComponent:@"Automation" isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES attributes:nil error:nil]) return;

    NSString* runID = [NSString stringWithUTF8String:getenv("MOSAIC_AUTOTEST_RUN_ID") ?: ""];
    if (runID.length == 0) runID = NSUUID.UUID.UUIDString;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safeRunID = [NSMutableString string];
    for (NSUInteger index = 0; index < runID.length; ++index) {
        unichar character = [runID characterAtIndex:index];
        if ([allowed characterIsMember:character]) [safeRunID appendFormat:@"%C", character];
    }
    if (safeRunID.length == 0) safeRunID = [NSUUID.UUID.UUIDString mutableCopy];

    CGFloat scale = MAX(1.0, self.mainWindow.screen.scale);
    UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
    format.scale = scale;
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc]
        initWithSize:self.mainWindow.bounds.size format:format];
    UIImage* image = [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        [self.mainWindow drawViewHierarchyInRect:self.mainWindow.bounds afterScreenUpdates:YES];
        (void)context;
    }];
    NSData* png = UIImagePNGRepresentation(image);
    if (png.length > 0) {
        NSURL* target = [directory URLByAppendingPathComponent:
            [safeRunID stringByAppendingPathExtension:@"png"]];
        [png writeToURL:target options:NSDataWritingAtomic error:nil];
    }
}

- (void)scheduleAutomationForHostController:(id<MosaicMobileHostController>)hostController {
    if (self.automationScheduled || hostController == nil) return;
    const char* bundleIdentifierValue = getenv("MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER");
    const char* importPathValue = getenv("MOSAIC_AUTOTEST_IMPORT_PATH");
    NSString* bundleIdentifier = bundleIdentifierValue != NULL
        ? [NSString stringWithUTF8String:bundleIdentifierValue] : nil;
    NSString* importPath = importPathValue != NULL
        ? [NSString stringWithUTF8String:importPathValue] : nil;
    if (bundleIdentifier.length == 0 && importPath.length == 0) return;
    self.automationScheduled = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.0 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        [hostController runAutomationForBundleIdentifier:bundleIdentifier importPath:importPath];
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(18.0 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        [self captureAutomationScreenshot];
    });
}

- (void)scheduleTerminalAutomation {
    const char* commandValue = getenv("MOSAIC_AUTOTEST_TERMINAL_COMMAND");
    if (commandValue == NULL || commandValue[0] == '\0') return;
    NSString* command = [NSString stringWithUTF8String:commandValue];
    if (command.length == 0) return;

    NSString* runID = [NSString stringWithUTF8String:getenv("MOSAIC_AUTOTEST_RUN_ID") ?: ""];
    if (runID.length == 0) runID = NSUUID.UUID.UUIDString;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safeRunID = [NSMutableString string];
    for (NSUInteger index = 0; index < runID.length; ++index) {
        unichar character = [runID characterAtIndex:index];
        if ([allowed characterIsMember:character]) [safeRunID appendFormat:@"%C", character];
    }
    if (safeRunID.length == 0) safeRunID = [NSUUID.UUID.UUIDString mutableCopy];

    self.terminalAutomationController = [[MosaicSystemTerminalController alloc] init];
    MosaicSystemTerminalController* controller = self.terminalAutomationController;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(2.0 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        [controller runCommandForAutomation:command
                                 completion:^(NSString* stdoutText,
                                              NSString* stderrText,
                                              NSInteger exitCode) {
            NSMutableString* report = [NSMutableString stringWithFormat:
                @"command: %@\nexit: %ld\n", command, (long)exitCode];
            if (stdoutText.length > 0) {
                [report appendString:@"stdout:\n"];
                [report appendString:stdoutText];
                if (![stdoutText hasSuffix:@"\n"]) [report appendString:@"\n"];
            }
            if (stderrText.length > 0) {
                [report appendString:@"stderr:\n"];
                [report appendString:stderrText];
                if (![stderrText hasSuffix:@"\n"]) [report appendString:@"\n"];
            }
            NSURL* documents = [NSFileManager.defaultManager
                URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
            NSURL* directory = [documents URLByAppendingPathComponent:
                @"Automation" isDirectory:YES];
            [NSFileManager.defaultManager createDirectoryAtURL:directory
                                      withIntermediateDirectories:YES
                                                       attributes:nil error:nil];
            NSURL* target = [directory URLByAppendingPathComponent:
                [safeRunID stringByAppendingString:@"-terminal.txt"]];
            [report writeToURL:target atomically:YES encoding:NSUTF8StringEncoding error:nil];
            NSLog(@"[MosaicTerminalAutomation] %@", report);
        }];
    });
}

- (void)routeURLContexts:(NSSet<UIOpenURLContext*>*)contexts
        toHostController:(id<MosaicMobileHostController>)hostController {
    if (contexts.count == 0 || hostController == nil) return;
    NSMutableArray<NSURL*>* importURLs = [NSMutableArray arrayWithCapacity:contexts.count];
    NSMutableArray<NSURL*>* launchURLs = [NSMutableArray array];
    for (UIOpenURLContext* context in contexts) {
        NSURL* url = context.URL;
        if (url == nil) continue;
        if ([url.scheme.lowercaseString isEqualToString:@"mosaic"]) [launchURLs addObject:url];
        else [importURLs addObject:url];
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        for (NSURL* launchURL in launchURLs) [hostController handleMosaicLaunchURL:launchURL];
        if (importURLs.count > 0) [hostController importExternalURLs:importURLs];
    });
}

- (UIViewController<MosaicMobileHostController>*)hostControllerForWindowScene:(UIWindowScene*)windowScene {
    id<MosaicPresentationThemeProvider> provider =
        [MosaicPresentationThemeRegistry.sharedRegistry selectedProviderForWindowScene:windowScene];
    NSAssert(provider != nil, @"At least one Mosaic presentation theme must support this scene.");
    id<MosaicPresentationThemeProvider> previousProvider = self.activeThemeProvider;
    if (previousProvider != provider &&
        [provider respondsToSelector:@selector(presentationThemeWillActivate)]) {
        [provider presentationThemeWillActivate];
    }
    [MosaicPresentationThemeRegistry.sharedRegistry markProviderActive:provider];
    self.activeThemeProvider = provider;
    if (previousProvider != nil && previousProvider != provider &&
        [previousProvider respondsToSelector:@selector(presentationThemeDidDeactivate)]) {
        [previousProvider presentationThemeDidDeactivate];
    }
    return [provider makeHostControllerForWindowScene:windowScene];
}

- (void)synchronizeDueToolchainsAfterDelay:(NSTimeInterval)delay {
    if (self.toolchainSyncInFlight) return;
    self.toolchainSyncInFlight = YES;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(MAX(0.0, delay) * NSEC_PER_SEC)),
                   dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        [MosaicToolchainManager.sharedManager
            synchronizeAutomaticPackagesWithCompletion:^(NSArray<NSError*>* errors) {
            if (errors.count > 0) {
                NSLog(@"[MosaicToolchains] periodic source sync completed with %lu error(s)",
                      (unsigned long)errors.count);
            }
            MOSAICSyncRunnerCompatibilityResources();
            [MosaicToolchainRefreshScheduler scheduleNextRefresh];
            dispatch_async(dispatch_get_main_queue(), ^{
                self.toolchainSyncInFlight = NO;
            });
        }];
    });
}

- (void)presentOnboardingIfNeededFrom:(UIViewController*)hostController {
    if (getenv("MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER") != NULL ||
        getenv("MOSAIC_AUTOTEST_IMPORT_PATH") != NULL) return;
    if (self.onboardingScheduled || ![MosaicStartupSetupController shouldPresentOnboarding]) return;
    self.onboardingScheduled = YES;
    MosaicStartupSetupController* setup = [[MosaicStartupSetupController alloc] init];
    setup.modalPresentationStyle = UIModalPresentationFullScreen;
    __weak MosaicStartupSetupController* weakSetup = setup;
    setup.completionHandler = ^{
        MosaicStartupSetupController* strongSetup = weakSetup;
        [strongSetup dismissViewControllerAnimated:YES completion:nil];
    };
    dispatch_async(dispatch_get_main_queue(), ^{
        if (hostController.presentedViewController == nil) {
            [hostController presentViewController:setup animated:NO completion:nil];
        }
    });
}

- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                 options:(UISceneConnectionOptions*)options {
    (void)session;
    if (![scene isKindOfClass:UIWindowScene.class]) return;
    UIWindowScene* windowScene = (UIWindowScene*)scene;

    self.mainWindow = [[UIWindow alloc] initWithWindowScene:windowScene];
    UIViewController<MosaicMobileHostController>* hostController =
        [self hostControllerForWindowScene:windowScene];
    self.mainWindow.rootViewController = hostController;
    [self.mainWindow makeKeyAndVisible];

    if ([hostController isKindOfClass:MosaicPhoneController.class]) {
        [MosaicExternalDisplayCoordinator.sharedCoordinator
            installForPrimaryController:hostController];
    }

    [self synchronizeDueToolchainsAfterDelay:1.0];
    [self presentOnboardingIfNeededFrom:hostController];
    [self routeURLContexts:options.URLContexts toHostController:hostController];
    [self scheduleAutomationForHostController:hostController];
    [self scheduleTerminalAutomation];
#if defined(MOSAIC_ENABLE_XEC_BENCHMARK) && MOSAIC_ENABLE_XEC_BENCHMARK
    if (getenv("MOSAIC_AUTOTEST_XEC_BENCHMARK") != NULL) {
        MOSAICRunXECDeviceBenchmark();
    }
#endif
}

- (void)sceneDidBecomeActive:(UIScene*)scene {
    (void)scene;
    [self synchronizeDueToolchainsAfterDelay:0.0];
}

- (void)scene:(UIScene*)scene openURLContexts:(NSSet<UIOpenURLContext*>*)URLContexts {
    (void)scene;
    UIViewController* root = self.mainWindow.rootViewController;
    if (![root conformsToProtocol:@protocol(MosaicMobileHostController)]) return;
    [self routeURLContexts:URLContexts toHostController:(id<MosaicMobileHostController>)root];
}

@end

int main(int argc, char* argv[]) {
    @autoreleasepool {
        MOSAICRunCompactStorageDeviceProbeIfRequested();
        MosaicConfigurePackagedGraphicsEnvironment();
        MosaicConfigureCompatibilityPackEnvironment();
        [MOSAICLogManager.sharedManager reconcileIncompleteSessions];
        [MOSAICDiagnosticsManager.sharedManager startMonitoring];
        MOSAICRegisterBuiltInAccountProviders();
        NSString* delegateClassName = NSStringFromClass(MosaicMobileSceneDelegate.class);
        return UIApplicationMain(argc, argv, nil, delegateClassName);
    }
}
