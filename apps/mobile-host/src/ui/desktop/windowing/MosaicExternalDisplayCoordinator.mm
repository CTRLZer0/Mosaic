/*
 * Mosaic — external display coordination.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: noninteractive external scene + phone companion controller.
 * Changelog:
 * - 2026-08-29: propagate authoritative guest termination to the phone shell.
 * - 2026-08-29: bind remote controls to scene-local focused guest ownership.
 * - 2026-08-29: remove process-global launch/focus inference from external display routing.
 * - 2026-08-29: support legacy external scenes and scene accessories.
 */
#import "MosaicExternalDisplayCoordinator.h"

#import <QuartzCore/QuartzCore.h>
#import <objc/message.h>

#include <math.h>

#import "MosaicDesktopExperienceController.h"
#import "MosaicDesktopGuestLaunchCoordinator.h"
#import "MosaicGuestConsoleController.h"
#import "MosaicLibrary.h"
#import "MosaicPhoneController.h"
#import "MosaicPhoneController+GuestLifecycle.h"
#import "MosaicPhoneExternalControlController.h"
#import "MosaicRemoteInputRouter.h"
#import "MosaicSceneDesktopExperienceController.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICExternalDisplayDidConnectNotification =
    @"MOSAICExternalDisplayDidConnectNotification";
NSNotificationName const MOSAICExternalDisplayDidDisconnectNotification =
    @"MOSAICExternalDisplayDidDisconnectNotification";

@interface MosaicExternalDisplayCoordinator ()
@property(nonatomic, weak, nullable) UIViewController* primaryController;
@property(nonatomic, strong, nullable) UIWindow* externalWindow;
@property(nonatomic, readwrite, strong, nullable) MosaicDesktopExperienceController* desktopController;
@property(nonatomic, strong, nullable) UIButton* controllerButton;
@property(nonatomic, strong, nullable) id sceneAccessoryRegistration;
@property(nonatomic, weak, nullable) MosaicGuestConsoleController* externalGuestController;
@end

@implementation MosaicExternalDisplayCoordinator

+ (instancetype)sharedCoordinator {
    static MosaicExternalDisplayCoordinator* coordinator;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        coordinator = [[self alloc] init];
        [NSNotificationCenter.defaultCenter addObserver:coordinator
                                               selector:@selector(guestDidTerminate:)
                                                   name:MOSAICGuestDidTerminateNotification
                                                 object:nil];
    });
    return coordinator;
}

- (void)guestDidTerminate:(NSNotification*)notification {
    MosaicGuestConsoleController* controller =
        [notification.object isKindOfClass:MosaicGuestConsoleController.class]
            ? (MosaicGuestConsoleController*)notification.object : nil;
    if (controller == nil) return;

    if (self.externalGuestController == controller) {
        [MosaicRemoteInputRouter.sharedRouter clearActiveGuestControllerIfMatches:controller];
        self.externalGuestController = nil;
    }
    if ([self.primaryController isKindOfClass:MosaicPhoneController.class]) {
        [(MosaicPhoneController*)self.primaryController mosaicHandleTerminalGuestController:controller];
    }
}

- (BOOL)isConnected { return self.externalWindow != nil && self.desktopController != nil; }

- (BOOL)hasExternalGuestInputTarget {
    MosaicGuestConsoleController* current = MosaicRemoteInputRouter.sharedRouter.activeGuestController;
    return self.externalGuestController != nil && current == self.externalGuestController;
}

- (void)installForPrimaryController:(UIViewController*)controller {
    if (controller == nil) return;
    if (self.primaryController != controller) {
        [self.controllerButton removeFromSuperview];
        self.controllerButton = nil;
        self.primaryController = controller;
    }
    [controller loadViewIfNeeded];
    [self installControllerButtonIfNeeded];
    [self registerSceneAccessoryIfAvailableFromController:controller];
}

- (void)installControllerButtonIfNeeded {
    UIViewController* controller = self.primaryController;
    if (controller == nil || self.controllerButton != nil) return;
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    button.translatesAutoresizingMaskIntoConstraints = NO;
    UIButtonConfiguration* configuration = [UIButtonConfiguration tintedButtonConfiguration];
    configuration.image = [UIImage systemImageNamed:@"display"];
    configuration.title = MOSAICL(@"phone.external_display");
    configuration.imagePadding = 5.0;
    configuration.cornerStyle = UIButtonConfigurationCornerStyleCapsule;
    configuration.contentInsets = NSDirectionalEdgeInsetsMake(8, 12, 8, 12);
    button.configuration = configuration;
    button.accessibilityLabel = MOSAICL(@"ui.external_display_coordinator.check_mosaic_external_display");
    button.hidden = !self.isConnected;
    [button addTarget:self action:@selector(controllerButtonTapped)
     forControlEvents:UIControlEventPrimaryActionTriggered];
    [controller.view addSubview:button];
    [NSLayoutConstraint activateConstraints:@[
        [button.topAnchor constraintEqualToAnchor:controller.view.safeAreaLayoutGuide.topAnchor constant:64.0],
        [button.centerXAnchor constraintEqualToAnchor:controller.view.centerXAnchor],
        [button.heightAnchor constraintEqualToConstant:38.0],
    ]];
    self.controllerButton = button;
}

- (void)registerSceneAccessoryIfAvailableFromController:(UIViewController*)controller {
    if (self.sceneAccessoryRegistration != nil) return;
    Class accessoryClass = NSClassFromString(@"UISceneAccessory");
    SEL factorySelector = NSSelectorFromString(@"externalNonInteractiveSceneAccessoryWithConfiguration:");
    SEL registerSelector = NSSelectorFromString(@"registerSceneAccessory:");
    if (accessoryClass == Nil || ![accessoryClass respondsToSelector:factorySelector] ||
        ![controller respondsToSelector:registerSelector]) return;

    UISceneConfiguration* sceneConfiguration = [[UISceneConfiguration alloc]
        initWithName:@"Mosaic External Display"
         sessionRole:UIWindowSceneSessionRoleExternalDisplayNonInteractive];
    sceneConfiguration.delegateClass = MosaicExternalDisplaySceneDelegate.class;
    typedef id (*AccessoryFactory)(id, SEL, UISceneConfiguration*);
    id accessory = ((AccessoryFactory)objc_msgSend)(accessoryClass, factorySelector, sceneConfiguration);
    if (accessory == nil) return;
    typedef id (*RegisterAccessory)(id, SEL, id);
    self.sceneAccessoryRegistration = ((RegisterAccessory)objc_msgSend)(controller,
                                                                         registerSelector,
                                                                         accessory);
}

- (void)externalDesktopFocusedGuest:(nullable MosaicGuestConsoleController*)controller
                            entryID:(nullable NSString*)entryID {
    (void)entryID;
    NSAssert(NSThread.isMainThread, @"External desktop focus is main-thread owned.");
    MosaicGuestConsoleController* previous = self.externalGuestController;
    self.externalGuestController = controller;

    MosaicRemoteInputRouter* router = MosaicRemoteInputRouter.sharedRouter;
    if (controller != nil) {
        router.activeGuestController = controller;
    } else if (previous != nil) {
        [router clearActiveGuestControllerIfMatches:previous];
    }
}

- (void)attachExternalWindowScene:(UIWindowScene*)windowScene {
    if (windowScene == nil || self.externalWindow.windowScene == windowScene) return;

    MosaicGuestConsoleController* previous = self.externalGuestController;
    [MosaicRemoteInputRouter.sharedRouter clearActiveGuestControllerIfMatches:previous];
    self.externalGuestController = nil;
    self.desktopController.focusedGuestDidChangeHandler = nil;
    self.externalWindow.hidden = YES;
    self.externalWindow.rootViewController = nil;

    MosaicSceneDesktopExperienceController* desktop =
        [[MosaicSceneDesktopExperienceController alloc] init];
    __weak __typeof__(self) weakSelf = self;
    desktop.focusedGuestDidChangeHandler = ^(MosaicGuestConsoleController* controller,
                                             NSString* entryID) {
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) [self externalDesktopFocusedGuest:controller entryID:entryID];
    };

    UIWindow* window = [[UIWindow alloc] initWithWindowScene:windowScene];
    window.rootViewController = desktop;
    window.backgroundColor = UIColor.blackColor;
    window.hidden = NO;
    self.desktopController = desktop;
    self.externalWindow = window;
    self.controllerButton.hidden = NO;
    [NSNotificationCenter.defaultCenter
        postNotificationName:MOSAICExternalDisplayDidConnectNotification object:self];
}

- (void)detachExternalWindowScene:(UIWindowScene*)windowScene {
    if (self.externalWindow == nil) return;
    if (windowScene != nil && self.externalWindow.windowScene != windowScene) return;

    self.desktopController.focusedGuestDidChangeHandler = nil;
    MosaicGuestConsoleController* previous = self.externalGuestController;
    self.externalGuestController = nil;
    [MosaicRemoteInputRouter.sharedRouter clearActiveGuestControllerIfMatches:previous];

    self.externalWindow.hidden = YES;
    self.externalWindow.rootViewController = nil;
    self.externalWindow = nil;
    self.desktopController = nil;
    self.controllerButton.hidden = YES;
    [NSNotificationCenter.defaultCenter
        postNotificationName:MOSAICExternalDisplayDidDisconnectNotification object:self];
}

- (BOOL)launchEntryOnExternalDisplay:(MOSAICLibraryEntry*)entry {
    if (entry == nil || self.desktopController == nil) return NO;
    NSString* encoded = [entry.entryID stringByAddingPercentEncodingWithAllowedCharacters:
        NSCharacterSet.URLPathAllowedCharacterSet] ?: entry.entryID;
    NSURL* launchURL = [NSURL URLWithString:[NSString stringWithFormat:@"mosaic://launch/%@", encoded]];
    if (launchURL == nil) return NO;

    // The desktop launch coordinator/resource manager owns admission. This call
    // only routes intent to the external scene; it must never infer capacity
    // from whichever guest currently owns the phone's remote-input focus.
    return [self.desktopController handleMosaicLaunchURL:launchURL];
}

- (nullable UIImage*)snapshotExternalDesktop {
    UIView* view = self.desktopController.view;
    if (view == nil || view.window == nil || CGRectIsEmpty(view.bounds)) return nil;
    CGSize source = view.bounds.size;
    CGFloat factor = MIN(1.0, 720.0 / MAX(source.width, 1.0));
    CGSize target = CGSizeMake(MAX(1.0, floor(source.width * factor)),
                               MAX(1.0, floor(source.height * factor)));
    UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
    format.scale = 1.0;
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc] initWithSize:target
                                                                                format:format];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        CGContextSaveGState(context.CGContext);
        CGContextScaleCTM(context.CGContext, factor, factor);
        [view.layer renderInContext:context.CGContext];
        CGContextRestoreGState(context.CGContext);
    }];
}

- (void)controllerButtonTapped {
    if (!self.isConnected || self.primaryController == nil ||
        self.primaryController.presentedViewController != nil) return;
    MosaicPhoneExternalControlController* control = [[MosaicPhoneExternalControlController alloc] init];
    UINavigationController* navigation = [[UINavigationController alloc]
        initWithRootViewController:control];
    navigation.modalPresentationStyle = UIModalPresentationFullScreen;
    [self.primaryController presentViewController:navigation animated:YES completion:nil];
}

@end

@implementation MosaicExternalDisplaySceneDelegate {
    __weak UIWindowScene* _connectedScene;
}
- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                 options:(UISceneConnectionOptions*)connectionOptions {
    (void)session; (void)connectionOptions;
    if (![scene isKindOfClass:UIWindowScene.class]) return;
    _connectedScene = (UIWindowScene*)scene;
    [MosaicExternalDisplayCoordinator.sharedCoordinator attachExternalWindowScene:(UIWindowScene*)scene];
}
- (void)sceneDidDisconnect:(UIScene*)scene {
    UIWindowScene* windowScene = [scene isKindOfClass:UIWindowScene.class]
        ? (UIWindowScene*)scene : _connectedScene;
    [MosaicExternalDisplayCoordinator.sharedCoordinator detachExternalWindowScene:windowScene];
    _connectedScene = nil;
}
@end

NS_ASSUME_NONNULL_END
