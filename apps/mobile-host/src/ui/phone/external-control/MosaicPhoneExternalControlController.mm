/*
 * Mosaic — phone external-display controls.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: trackpad, keyboard and launcher for the external Mosaic desktop.
 * Changelog:
 * - 2026-08-31: move relative pointer acceleration and scroll filtering into shared runtime policy.
 * - 2026-08-29: add velocity-adaptive precision pointer acceleration.
 * - 2026-08-29: enforce external guest ownership in the controller UI.
 * - 2026-08-29: harden compact/landscape layout and keyboard capture.
 * - 2026-08-29: initial controller-mode implementation.
 */
#import "MosaicPhoneExternalControlController.h"

#import "MosaicExternalDisplayCoordinator.h"
#import "MosaicLibrary.h"
#import "MosaicRemoteInputRouter.h"
#import "MosaicLocalization.h"

#include <mosaic/runtime/TrackpadInputEngine.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicExternalKeyboardCaptureView : UIView <UIKeyInput>
@property(nonatomic, copy, nullable) void (^textHandler)(NSString* text);
@property(nonatomic, copy, nullable) void (^deleteHandler)(void);
@end

@implementation MosaicExternalKeyboardCaptureView
- (BOOL)canBecomeFirstResponder { return YES; }
- (BOOL)hasText { return NO; }
- (void)insertText:(NSString*)text {
    if (text.length > 0 && self.textHandler != nil) self.textHandler(text);
}
- (void)deleteBackward {
    if (self.deleteHandler != nil) self.deleteHandler();
}
@end

@interface MosaicPhoneExternalControlController ()
@property(nonatomic, strong) UILabel* statusLabel;
@property(nonatomic, strong) UIImageView* previewView;
@property(nonatomic, strong) NSLayoutConstraint* previewHeightConstraint;
@property(nonatomic, strong) UIView* trackpadView;
@property(nonatomic, strong) UIView* cursorView;
@property(nonatomic, strong) UIStackView* launcherStack;
@property(nonatomic, strong) MosaicExternalKeyboardCaptureView* keyboardCapture;
@property(nonatomic, assign) CGPoint normalizedCursor;
@property(nonatomic, assign) NSUInteger heldButtons;
@property(nonatomic, strong, nullable) NSTimer* previewTimer;
@end

@implementation MosaicPhoneExternalControlController {
    mosaic::runtime::TrackpadInputEngine _trackpadEngine;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.title = MOSAICL(@"logs.overview.display");
    self.normalizedCursor = CGPointMake(0.5, 0.5);
    _trackpadEngine.reset({0.5, 0.5});
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                             target:self action:@selector(doneTapped)];

    self.statusLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.statusLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.statusLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleSubheadline];
    self.statusLabel.textColor = UIColor.secondaryLabelColor;
    self.statusLabel.numberOfLines = 2;
    [self.view addSubview:self.statusLabel];

    self.previewView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.previewView.translatesAutoresizingMaskIntoConstraints = NO;
    self.previewView.contentMode = UIViewContentModeScaleAspectFit;
    self.previewView.backgroundColor = UIColor.blackColor;
    self.previewView.layer.cornerRadius = 14.0;
    self.previewView.layer.cornerCurve = kCACornerCurveContinuous;
    self.previewView.clipsToBounds = YES;
    [self.view addSubview:self.previewView];
    self.previewHeightConstraint = [self.previewView.heightAnchor constraintEqualToConstant:150.0];

    UILabel* appsTitle = [[UILabel alloc] initWithFrame:CGRectZero];
    appsTitle.translatesAutoresizingMaskIntoConstraints = NO;
    appsTitle.text = MOSAICL(@"common.applications");
    appsTitle.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    [self.view addSubview:appsTitle];

    UIScrollView* launcherScroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
    launcherScroll.translatesAutoresizingMaskIntoConstraints = NO;
    launcherScroll.showsHorizontalScrollIndicator = NO;
    [self.view addSubview:launcherScroll];

    self.launcherStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    self.launcherStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.launcherStack.axis = UILayoutConstraintAxisHorizontal;
    self.launcherStack.alignment = UIStackViewAlignmentCenter;
    self.launcherStack.spacing = 12.0;
    [launcherScroll addSubview:self.launcherStack];

    self.trackpadView = [[UIView alloc] initWithFrame:CGRectZero];
    self.trackpadView.translatesAutoresizingMaskIntoConstraints = NO;
    self.trackpadView.backgroundColor = UIColor.secondarySystemBackgroundColor;
    self.trackpadView.layer.cornerRadius = 22.0;
    self.trackpadView.layer.cornerCurve = kCACornerCurveContinuous;
    self.trackpadView.layer.borderWidth = 1.0 / UIScreen.mainScreen.scale;
    self.trackpadView.layer.borderColor = UIColor.separatorColor.CGColor;
    self.trackpadView.multipleTouchEnabled = YES;
    [self.view addSubview:self.trackpadView];

    self.cursorView = [[UIView alloc] initWithFrame:CGRectZero];
    self.cursorView.bounds = CGRectMake(0, 0, 18, 18);
    self.cursorView.backgroundColor = UIColor.labelColor;
    self.cursorView.layer.cornerRadius = 9.0;
    self.cursorView.layer.borderWidth = 2.0;
    self.cursorView.layer.borderColor = UIColor.systemBackgroundColor.CGColor;
    self.cursorView.userInteractionEnabled = NO;
    [self.trackpadView addSubview:self.cursorView];

    UIPanGestureRecognizer* pointerPan = [[UIPanGestureRecognizer alloc]
        initWithTarget:self action:@selector(pointerPan:)];
    pointerPan.minimumNumberOfTouches = 1;
    pointerPan.maximumNumberOfTouches = 1;
    [self.trackpadView addGestureRecognizer:pointerPan];

    UIPanGestureRecognizer* scrollPan = [[UIPanGestureRecognizer alloc]
        initWithTarget:self action:@selector(scrollPan:)];
    scrollPan.minimumNumberOfTouches = 2;
    scrollPan.maximumNumberOfTouches = 2;
    [self.trackpadView addGestureRecognizer:scrollPan];

    UITapGestureRecognizer* primaryTap = [[UITapGestureRecognizer alloc]
        initWithTarget:self action:@selector(primaryTap:)];
    [self.trackpadView addGestureRecognizer:primaryTap];
    UITapGestureRecognizer* secondaryTap = [[UITapGestureRecognizer alloc]
        initWithTarget:self action:@selector(secondaryTap:)];
    secondaryTap.numberOfTouchesRequired = 2;
    [self.trackpadView addGestureRecognizer:secondaryTap];

    UIButton* left = [self controlButton:@"Click" symbol:@"cursorarrow.click"];
    [left addTarget:self action:@selector(leftDown:) forControlEvents:UIControlEventTouchDown];
    [left addTarget:self action:@selector(leftUp:) forControlEvents:
        UIControlEventTouchUpInside | UIControlEventTouchUpOutside | UIControlEventTouchCancel];
    UIButton* right = [self controlButton:@"Secondario" symbol:@"cursorarrow.rays"];
    [right addTarget:self action:@selector(rightDown:) forControlEvents:UIControlEventTouchDown];
    [right addTarget:self action:@selector(rightUp:) forControlEvents:
        UIControlEventTouchUpInside | UIControlEventTouchUpOutside | UIControlEventTouchCancel];
    UIButton* keyboard = [self controlButton:@"Tastiera" symbol:@"keyboard"];
    [keyboard addTarget:self action:@selector(showKeyboard)
       forControlEvents:UIControlEventPrimaryActionTriggered];

    UIStackView* buttons = [[UIStackView alloc] initWithArrangedSubviews:@[left, right, keyboard]];
    buttons.translatesAutoresizingMaskIntoConstraints = NO;
    buttons.axis = UILayoutConstraintAxisHorizontal;
    buttons.spacing = 10.0;
    buttons.distribution = UIStackViewDistributionFillEqually;
    [self.view addSubview:buttons];

    self.keyboardCapture = [[MosaicExternalKeyboardCaptureView alloc] initWithFrame:CGRectZero];
    self.keyboardCapture.translatesAutoresizingMaskIntoConstraints = NO;
    self.keyboardCapture.alpha = 0.01;
    self.keyboardCapture.userInteractionEnabled = NO;
    __weak __typeof__(self) weakSelf = self;
    self.keyboardCapture.textHandler = ^(NSString* text) { [weakSelf sendText:text]; };
    self.keyboardCapture.deleteHandler = ^{ [weakSelf sendDelete]; };
    [self.view addSubview:self.keyboardCapture];

    [NSLayoutConstraint activateConstraints:@[
        [self.statusLabel.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor constant:8.0],
        [self.statusLabel.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:18.0],
        [self.statusLabel.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-18.0],
        [self.previewView.topAnchor constraintEqualToAnchor:self.statusLabel.bottomAnchor constant:8.0],
        [self.previewView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:18.0],
        [self.previewView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-18.0],
        self.previewHeightConstraint,
        [appsTitle.topAnchor constraintEqualToAnchor:self.previewView.bottomAnchor constant:10.0],
        [appsTitle.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:18.0],
        [launcherScroll.topAnchor constraintEqualToAnchor:appsTitle.bottomAnchor constant:6.0],
        [launcherScroll.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [launcherScroll.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [launcherScroll.heightAnchor constraintEqualToConstant:72.0],
        [self.launcherStack.topAnchor constraintEqualToAnchor:launcherScroll.contentLayoutGuide.topAnchor],
        [self.launcherStack.bottomAnchor constraintEqualToAnchor:launcherScroll.contentLayoutGuide.bottomAnchor],
        [self.launcherStack.leadingAnchor constraintEqualToAnchor:launcherScroll.contentLayoutGuide.leadingAnchor constant:18.0],
        [self.launcherStack.trailingAnchor constraintEqualToAnchor:launcherScroll.contentLayoutGuide.trailingAnchor constant:-18.0],
        [self.launcherStack.heightAnchor constraintEqualToAnchor:launcherScroll.frameLayoutGuide.heightAnchor],
        [self.trackpadView.topAnchor constraintEqualToAnchor:launcherScroll.bottomAnchor constant:10.0],
        [self.trackpadView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:18.0],
        [self.trackpadView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-18.0],
        [self.trackpadView.bottomAnchor constraintEqualToAnchor:buttons.topAnchor constant:-10.0],
        [self.trackpadView.heightAnchor constraintGreaterThanOrEqualToConstant:110.0],
        [buttons.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor constant:18.0],
        [buttons.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor constant:-18.0],
        [buttons.bottomAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.bottomAnchor constant:-8.0],
        [buttons.heightAnchor constraintEqualToConstant:46.0],
        [self.keyboardCapture.widthAnchor constraintEqualToConstant:1.0],
        [self.keyboardCapture.heightAnchor constraintEqualToConstant:1.0],
        [self.keyboardCapture.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.keyboardCapture.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    ]];

    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(stateChanged:)
                                               name:MOSAICRemoteInputTargetDidChangeNotification object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(stateChanged:)
                                               name:MOSAICExternalDisplayDidConnectNotification object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self selector:@selector(displayDisconnected:)
                                               name:MOSAICExternalDisplayDidDisconnectNotification object:nil];
    [self rebuildLauncher];
    [self refreshState];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self.previewTimer invalidate];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    [self refreshPreview];
    self.previewTimer = [NSTimer scheduledTimerWithTimeInterval:0.8 target:self
        selector:@selector(refreshPreview) userInfo:nil repeats:YES];
}

- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    [self.previewTimer invalidate];
    self.previewTimer = nil;
    [self releaseHeldButtons];
    _trackpadEngine.reset({(double)self.normalizedCursor.x, (double)self.normalizedCursor.y});
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    BOOL landscape = self.view.bounds.size.width > self.view.bounds.size.height;
    self.previewHeightConstraint.constant = landscape ? 0.0 : 150.0;
    self.previewView.hidden = landscape;
    CGSize size = self.trackpadView.bounds.size;
    self.cursorView.center = CGPointMake(size.width * self.normalizedCursor.x,
                                         size.height * self.normalizedCursor.y);
}

- (UIButton*)controlButton:(NSString*)title symbol:(NSString*)symbol {
    UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
    UIButtonConfiguration* configuration = [UIButtonConfiguration tintedButtonConfiguration];
    configuration.title = title;
    configuration.image = [UIImage systemImageNamed:symbol];
    configuration.imagePadding = 6.0;
    configuration.cornerStyle = UIButtonConfigurationCornerStyleLarge;
    button.configuration = configuration;
    return button;
}

- (void)rebuildLauncher {
    for (UIView* view in self.launcherStack.arrangedSubviews.copy) {
        [self.launcherStack removeArrangedSubview:view];
        [view removeFromSuperview];
    }
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        UIButton* button = [UIButton buttonWithType:UIButtonTypeCustom];
        button.translatesAutoresizingMaskIntoConstraints = NO;
        [button setImage:[MOSAICLibraryManager.sharedManager iconForEntry:entry]
                forState:UIControlStateNormal];
        button.imageView.contentMode = UIViewContentModeScaleAspectFill;
        button.imageView.layer.cornerRadius = 13.0;
        button.imageView.layer.cornerCurve = kCACornerCurveContinuous;
        button.imageView.clipsToBounds = YES;
        button.accessibilityLabel = entry.name;
        button.accessibilityIdentifier = entry.entryID;
        [button addTarget:self action:@selector(appTapped:)
         forControlEvents:UIControlEventPrimaryActionTriggered];
        [button.widthAnchor constraintEqualToConstant:62.0].active = YES;
        [button.heightAnchor constraintEqualToConstant:62.0].active = YES;
        [self.launcherStack addArrangedSubview:button];
    }
}

- (void)appTapped:(UIButton*)button {
    MOSAICLibraryEntry* target = nil;
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.entryID isEqualToString:button.accessibilityIdentifier]) { target = entry; break; }
    }
    if (target == nil) return;
    if (![MosaicExternalDisplayCoordinator.sharedCoordinator launchEntryOnExternalDisplay:target]) {
        UIAlertController* alert = [UIAlertController alertControllerWithTitle:MOSAICL(@"phone.external.runner_busy")
            message:MOSAICL(@"phone.external.a_guest_is_already_active_on_another_mosaic_su")
            preferredStyle:UIAlertControllerStyleAlert];
        [alert addAction:[UIAlertAction actionWithTitle:MOSAICL(@"common.ok") style:UIAlertActionStyleDefault handler:nil]];
        [self presentViewController:alert animated:YES completion:nil];
        return;
    }
    [self refreshState];
}

- (void)pointerPan:(UIPanGestureRecognizer*)gesture {
    if (gesture.state == UIGestureRecognizerStateEnded ||
        gesture.state == UIGestureRecognizerStateCancelled ||
        gesture.state == UIGestureRecognizerStateFailed) {
        // Clear timing history without moving the logical cursor. A future pan
        // starts at precision gain even if UIKit reuses recognizer instances.
        _trackpadEngine.reset({(double)self.normalizedCursor.x,
                               (double)self.normalizedCursor.y});
        return;
    }
    if (gesture.state != UIGestureRecognizerStateBegan &&
        gesture.state != UIGestureRecognizerStateChanged) return;

    CGPoint translation = [gesture translationInView:self.trackpadView];
    [gesture setTranslation:CGPointZero inView:self.trackpadView];
    CGSize size = self.trackpadView.bounds.size;
    if (size.width <= 1.0 || size.height <= 1.0) return;

    if (gesture.state == UIGestureRecognizerStateBegan) {
        _trackpadEngine.reset({(double)self.normalizedCursor.x,
                               (double)self.normalizedCursor.y});
    }

    const mosaic::runtime::TrackpadPointerResult movement = _trackpadEngine.move(
        {(double)translation.x, (double)translation.y},
        {(double)size.width, (double)size.height},
        CACurrentMediaTime(),
        (uint32_t)self.heldButtons);
    if (!movement.valid || !movement.changed) return;

    self.normalizedCursor = CGPointMake((CGFloat)movement.normalizedPoint.x,
                                        (CGFloat)movement.normalizedPoint.y);
    self.cursorView.center = CGPointMake(size.width * self.normalizedCursor.x,
                                         size.height * self.normalizedCursor.y);
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseMove"
        normalizedPoint:self.normalizedCursor buttons:self.heldButtons button:0];
}

- (void)scrollPan:(UIPanGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateChanged) return;
    CGPoint rawDelta = [gesture translationInView:self.trackpadView];
    [gesture setTranslation:CGPointZero inView:self.trackpadView];
    const mosaic::runtime::TrackpadScrollResult scroll = _trackpadEngine.scroll(
        {(double)rawDelta.x, (double)rawDelta.y});
    if (!scroll.valid || !scroll.changed) return;
    [MosaicRemoteInputRouter.sharedRouter sendScrollAtNormalizedPoint:self.normalizedCursor
                                                               deltaX:(CGFloat)scroll.delta.x
                                                               deltaY:(CGFloat)scroll.delta.y];
}

- (void)primaryTap:(UITapGestureRecognizer*)gesture {
    if (gesture.state == UIGestureRecognizerStateEnded) [self clickButton:0 mask:1];
}
- (void)secondaryTap:(UITapGestureRecognizer*)gesture {
    if (gesture.state == UIGestureRecognizerStateEnded) [self clickButton:1 mask:2];
}
- (void)clickButton:(NSInteger)button mask:(NSUInteger)mask {
    MosaicRemoteInputRouter* router = MosaicRemoteInputRouter.sharedRouter;
    [router sendPointerPhase:@"mouseDown" normalizedPoint:self.normalizedCursor buttons:mask button:button];
    [router sendPointerPhase:@"mouseUp" normalizedPoint:self.normalizedCursor buttons:0 button:button];
}

- (void)leftDown:(UIButton*)sender {
    (void)sender; self.heldButtons |= 1;
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseDown"
        normalizedPoint:self.normalizedCursor buttons:self.heldButtons button:0];
}
- (void)leftUp:(UIButton*)sender {
    (void)sender; self.heldButtons &= ~((NSUInteger)1);
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseUp"
        normalizedPoint:self.normalizedCursor buttons:self.heldButtons button:0];
}
- (void)rightDown:(UIButton*)sender {
    (void)sender; self.heldButtons |= 2;
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseDown"
        normalizedPoint:self.normalizedCursor buttons:self.heldButtons button:1];
}
- (void)rightUp:(UIButton*)sender {
    (void)sender; self.heldButtons &= ~((NSUInteger)2);
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseUp"
        normalizedPoint:self.normalizedCursor buttons:self.heldButtons button:1];
}

- (void)releaseHeldButtons {
    MosaicRemoteInputRouter* router = MosaicRemoteInputRouter.sharedRouter;
    if ((self.heldButtons & 1) != 0) {
        self.heldButtons &= ~((NSUInteger)1);
        [router sendPointerPhase:@"mouseUp" normalizedPoint:self.normalizedCursor
                         buttons:self.heldButtons button:0];
    }
    if ((self.heldButtons & 2) != 0) {
        self.heldButtons &= ~((NSUInteger)2);
        [router sendPointerPhase:@"mouseUp" normalizedPoint:self.normalizedCursor
                         buttons:self.heldButtons button:1];
    }
}

- (void)showKeyboard {
    if (MosaicExternalDisplayCoordinator.sharedCoordinator.hasExternalGuestInputTarget) {
        [self.keyboardCapture becomeFirstResponder];
    }
}
- (void)sendText:(NSString*)text {
    if (!MosaicExternalDisplayCoordinator.sharedCoordinator.hasExternalGuestInputTarget) return;
    MosaicRemoteInputRouter* router = MosaicRemoteInputRouter.sharedRouter;
    [router sendKeyPhase:@"keyDown" keyCode:0 characters:text modifiers:0 isRepeat:NO];
    [router sendKeyPhase:@"keyUp" keyCode:0 characters:text modifiers:0 isRepeat:NO];
}
- (void)sendDelete {
    if (!MosaicExternalDisplayCoordinator.sharedCoordinator.hasExternalGuestInputTarget) return;
    MosaicRemoteInputRouter* router = MosaicRemoteInputRouter.sharedRouter;
    [router sendKeyPhase:@"keyDown" keyCode:51 characters:@"" modifiers:0 isRepeat:NO];
    [router sendKeyPhase:@"keyUp" keyCode:51 characters:@"" modifiers:0 isRepeat:NO];
}

- (void)refreshState {
    MosaicExternalDisplayCoordinator* display = MosaicExternalDisplayCoordinator.sharedCoordinator;
    BOOL externalTarget = display.hasExternalGuestInputTarget;
    BOOL anyGuest = MosaicRemoteInputRouter.sharedRouter.hasActiveGuest;
    if (!display.isConnected) self.statusLabel.text = MOSAICL(@"phone.external.monitor_disconnected");
    else if (externalTarget) self.statusLabel.text = MOSAICL(@"phone.external.monitor_connected_guest_control_active");
    else if (anyGuest) self.statusLabel.text = MOSAICL(@"phone.external.monitor_connected_guest_active_on_iphone");
    else self.statusLabel.text = MOSAICL(@"phone.external.monitor_connected_choose_an_app_to_launch");
    self.trackpadView.userInteractionEnabled = display.isConnected && externalTarget;
    self.trackpadView.alpha = externalTarget ? 1.0 : 0.45;
}

- (void)refreshPreview {
    if (!self.previewView.hidden) {
        self.previewView.image = [MosaicExternalDisplayCoordinator.sharedCoordinator snapshotExternalDesktop];
    }
}
- (void)stateChanged:(NSNotification*)notification { (void)notification; [self refreshState]; }
- (void)displayDisconnected:(NSNotification*)notification {
    (void)notification; [self refreshState]; [self dismissViewControllerAnimated:YES completion:nil];
}
- (void)doneTapped { [self dismissViewControllerAnimated:YES completion:nil]; }

@end

NS_ASSUME_NONNULL_END
