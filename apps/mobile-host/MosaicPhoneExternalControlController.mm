/*
 * Mosaic — phone external-display controls.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: trackpad, keyboard and launcher for the external Mosaic desktop.
 * Changelog:
 * - 2026-08-29: harden compact/landscape layout and keyboard capture.
 * - 2026-08-29: initial controller-mode implementation.
 */
#import "MosaicPhoneExternalControlController.h"

#import "MosaicExternalDisplayCoordinator.h"
#import "MosaicLibrary.h"
#import "MosaicRemoteInputRouter.h"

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

@implementation MosaicPhoneExternalControlController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.title = @"Display";
    self.normalizedCursor = CGPointMake(0.5, 0.5);

    UIBarButtonItem* done = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                             target:self
                             action:@selector(doneTapped)];
    self.navigationItem.rightBarButtonItem = done;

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
    appsTitle.text = @"Applicazioni";
    appsTitle.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
    [self.view addSubview:appsTitle];

    UIScrollView* launcherScroll = [[UIScrollView alloc] initWithFrame:CGRectZero];
    launcherScroll.translatesAutoresizingMaskIntoConstraints = NO;
    launcherScroll.showsHorizontalScrollIndicator = NO;
    [self.view addSubview:launcherScroll];

    self.launcherStack = [[UIStackView alloc] initWithFrame:CGRectZero];
    self.launcherStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.launcherStack.axis = UILayoutConstraintAxisHorizontal;
    self.launcherStack.alignment = UIStackViewAlignmentTop;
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

    UITapGestureRecognizer* click = [[UITapGestureRecognizer alloc]
        initWithTarget:self action:@selector(primaryTap:)];
    click.numberOfTouchesRequired = 1;
    [self.trackpadView addGestureRecognizer:click];

    UITapGestureRecognizer* secondary = [[UITapGestureRecognizer alloc]
        initWithTarget:self action:@selector(secondaryTap:)];
    secondary.numberOfTouchesRequired = 2;
    [self.trackpadView addGestureRecognizer:secondary];

    UIButton* leftButton = [self mouseButtonWithTitle:@"Click" symbol:@"cursorarrow.click"];
    [leftButton addTarget:self action:@selector(leftDown:) forControlEvents:UIControlEventTouchDown];
    [leftButton addTarget:self action:@selector(leftUp:) forControlEvents:
        UIControlEventTouchUpInside | UIControlEventTouchUpOutside | UIControlEventTouchCancel];

    UIButton* rightButton = [self mouseButtonWithTitle:@"Secondario" symbol:@"cursorarrow.rays"];
    [rightButton addTarget:self action:@selector(rightDown:) forControlEvents:UIControlEventTouchDown];
    [rightButton addTarget:self action:@selector(rightUp:) forControlEvents:
        UIControlEventTouchUpInside | UIControlEventTouchUpOutside | UIControlEventTouchCancel];

    UIButton* keyboardButton = [self mouseButtonWithTitle:@"Tastiera" symbol:@"keyboard"];
    [keyboardButton addTarget:self action:@selector(showKeyboard)
             forControlEvents:UIControlEventPrimaryActionTriggered];

    UIStackView* buttons = [[UIStackView alloc]
        initWithArrangedSubviews:@[leftButton, rightButton, keyboardButton]];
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

    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(remoteTargetChanged:)
                                               name:MOSAICRemoteInputTargetDidChangeNotification
                                             object:nil];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(externalDisplayChanged:)
                                               name:MOSAICExternalDisplayDidDisconnectNotification
                                             object:nil];
    [self rebuildLauncher];
    [self refreshStatus];
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self.previewTimer invalidate];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    [self refreshPreview];
    self.previewTimer = [NSTimer scheduledTimerWithTimeInterval:0.8
                                                         target:self
                                                       selector:@selector(refreshPreview)
                                                       userInfo:nil
                                                        repeats:YES];
}

- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    [self.previewTimer invalidate];
    self.previewTimer = nil;
    [self releaseHeldButtons];
}

- (void)viewDidLayoutSubviews {
    [super viewDidLayoutSubviews];
    BOOL landscape = self.view.bounds.size.width > self.view.bounds.size.height;
    CGFloat desiredPreviewHeight = landscape ? 0.0 : 150.0;
    if (fabs(self.previewHeightConstraint.constant - desiredPreviewHeight) > 0.5) {
        self.previewHeightConstraint.constant = desiredPreviewHeight;
    }
    self.previewView.hidden = landscape;
    CGSize size = self.trackpadView.bounds.size;
    self.cursorView.center = CGPointMake(size.width * self.normalizedCursor.x,
                                         size.height * self.normalizedCursor.y);
}

- (UIButton*)mouseButtonWithTitle:(NSString*)title symbol:(NSString*)symbol {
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
    NSString* entryID = button.accessibilityIdentifier;
    MOSAICLibraryEntry* target = nil;
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.entryID isEqualToString:entryID]) { target = entry; break; }
    }
    if (target == nil) return;
    [MosaicExternalDisplayCoordinator.sharedCoordinator launchEntryOnExternalDisplay:target];
    [self refreshStatus];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.35 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{ [self refreshPreview]; });
}

- (void)pointerPan:(UIPanGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateBegan &&
        gesture.state != UIGestureRecognizerStateChanged) return;
    CGPoint translation = [gesture translationInView:self.trackpadView];
    [gesture setTranslation:CGPointZero inView:self.trackpadView];
    CGSize size = self.trackpadView.bounds.size;
    if (size.width <= 1.0 || size.height <= 1.0) return;
    const CGFloat sensitivity = 1.35;
    self.normalizedCursor = CGPointMake(
        MIN(1.0, MAX(0.0, self.normalizedCursor.x + translation.x / size.width * sensitivity)),
        MIN(1.0, MAX(0.0, self.normalizedCursor.y + translation.y / size.height * sensitivity)));
    self.cursorView.center = CGPointMake(size.width * self.normalizedCursor.x,
                                         size.height * self.normalizedCursor.y);
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseMove"
                                           normalizedPoint:self.normalizedCursor
                                                  buttons:self.heldButtons
                                                   button:0];
}

- (void)scrollPan:(UIPanGestureRecognizer*)gesture {
    if (gesture.state != UIGestureRecognizerStateChanged) return;
    CGPoint delta = [gesture translationInView:self.trackpadView];
    [gesture setTranslation:CGPointZero inView:self.trackpadView];
    [MosaicRemoteInputRouter.sharedRouter sendScrollAtNormalizedPoint:self.normalizedCursor
                                                               deltaX:delta.x
                                                               deltaY:-delta.y];
}

- (void)primaryTap:(UITapGestureRecognizer*)gesture {
    if (gesture.state == UIGestureRecognizerStateEnded) [self clickButton:0 mask:1];
}

- (void)secondaryTap:(UITapGestureRecognizer*)gesture {
    if (gesture.state == UIGestureRecognizerStateEnded) [self clickButton:1 mask:2];
}

- (void)clickButton:(NSInteger)button mask:(NSUInteger)mask {
    MosaicRemoteInputRouter* router = MosaicRemoteInputRouter.sharedRouter;
    [router sendPointerPhase:@"mouseDown" normalizedPoint:self.normalizedCursor
                     buttons:mask button:button];
    [router sendPointerPhase:@"mouseUp" normalizedPoint:self.normalizedCursor
                     buttons:0 button:button];
}

- (void)leftDown:(UIButton*)button {
    (void)button;
    self.heldButtons |= 1;
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseDown"
                                           normalizedPoint:self.normalizedCursor
                                                  buttons:self.heldButtons
                                                   button:0];
}
- (void)leftUp:(UIButton*)button {
    (void)button;
    self.heldButtons &= ~((NSUInteger)1);
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseUp"
                                           normalizedPoint:self.normalizedCursor
                                                  buttons:self.heldButtons
                                                   button:0];
}
- (void)rightDown:(UIButton*)button {
    (void)button;
    self.heldButtons |= 2;
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseDown"
                                           normalizedPoint:self.normalizedCursor
                                                  buttons:self.heldButtons
                                                   button:1];
}
- (void)rightUp:(UIButton*)button {
    (void)button;
    self.heldButtons &= ~((NSUInteger)2);
    [MosaicRemoteInputRouter.sharedRouter sendPointerPhase:@"mouseUp"
                                           normalizedPoint:self.normalizedCursor
                                                  buttons:self.heldButtons
                                                   button:1];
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

- (void)showKeyboard { [self.keyboardCapture becomeFirstResponder]; }

- (void)sendText:(NSString*)text {
    MosaicRemoteInputRouter* router = MosaicRemoteInputRouter.sharedRouter;
    [router sendKeyPhase:@"keyDown" keyCode:0 characters:text modifiers:0 isRepeat:NO];
    [router sendKeyPhase:@"keyUp" keyCode:0 characters:text modifiers:0 isRepeat:NO];
}

- (void)sendDelete {
    MosaicRemoteInputRouter* router = MosaicRemoteInputRouter.sharedRouter;
    [router sendKeyPhase:@"keyDown" keyCode:51 characters:@"" modifiers:0 isRepeat:NO];
    [router sendKeyPhase:@"keyUp" keyCode:51 characters:@"" modifiers:0 isRepeat:NO];
}

- (void)refreshStatus {
    BOOL display = MosaicExternalDisplayCoordinator.sharedCoordinator.isConnected;
    BOOL guest = MosaicRemoteInputRouter.sharedRouter.hasActiveGuest;
    self.statusLabel.text = display
        ? (guest ? @"Monitor connesso · controllo guest attivo"
                 : @"Monitor connesso · scegli un'app da avviare")
        : @"Monitor disconnesso";
    self.trackpadView.userInteractionEnabled = display && guest;
    self.trackpadView.alpha = display && guest ? 1.0 : 0.45;
}

- (void)refreshPreview {
    if (self.previewView.hidden) return;
    self.previewView.image = [MosaicExternalDisplayCoordinator.sharedCoordinator snapshotExternalDesktop];
}

- (void)remoteTargetChanged:(NSNotification*)notification {
    (void)notification;
    [self refreshStatus];
}

- (void)externalDisplayChanged:(NSNotification*)notification {
    (void)notification;
    [self refreshStatus];
    if (!MosaicExternalDisplayCoordinator.sharedCoordinator.isConnected) {
        [self dismissViewControllerAnimated:YES completion:nil];
    }
}

- (void)doneTapped { [self dismissViewControllerAnimated:YES completion:nil]; }

@end

NS_ASSUME_NONNULL_END
