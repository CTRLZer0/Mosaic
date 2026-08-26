#import "MosaicGuestConsoleController.h"

#import "MosaicLaunch.h"
#import "MosaicLogManager.h"

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestConsoleController ()
@property(nonatomic, copy) NSString* bundlePath;
@property(nonatomic, copy) NSString* appName;
@property(nonatomic, copy, nullable) NSString* appVersion;
@property(nonatomic, copy, nullable) NSString* bundleIdentifier;
@property(nonatomic, strong) UITextView* consoleView;
@property(nonatomic, strong) UIActivityIndicatorView* activityView;
@property(nonatomic, strong) UIView* guestSurfaceView;
@property(nonatomic, strong) UIView* guestCanvasView;
@property(nonatomic, strong) UILabel* guestTitleLabel;
@property(nonatomic, strong) UILabel* guestEventLabel;
@property(nonatomic, assign) BOOL launched;
@property(nonatomic, copy, nullable) NSString* logSessionID;
@end

@implementation MosaicGuestConsoleController

- (instancetype)initWithBundlePath:(NSString*)bundlePath
                          appName:(NSString*)appName
                       appVersion:(nullable NSString*)appVersion
                 bundleIdentifier:(nullable NSString*)bundleIdentifier {
    self = [super initWithNibName:nil bundle:nil];
    if (self) {
        _bundlePath = [bundlePath copy];
        _appName = [appName copy];
        _appVersion = [appVersion copy];
        _bundleIdentifier = [bundleIdentifier copy];
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.title = self.appName.length > 0 ? self.appName : @"Guest";

    UIBarButtonItem* close =
        [[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemDone
                                                      target:self
                                                      action:@selector(closeTapped)];
    self.navigationItem.rightBarButtonItem = close;

    self.consoleView = [[UITextView alloc] initWithFrame:CGRectZero];
    self.consoleView.translatesAutoresizingMaskIntoConstraints = NO;
    self.consoleView.backgroundColor = UIColor.blackColor;
    self.consoleView.textColor = UIColor.whiteColor;
    self.consoleView.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular];
    self.consoleView.editable = NO;
    self.consoleView.selectable = YES;
    self.consoleView.alwaysBounceVertical = YES;
    self.consoleView.textContainerInset = UIEdgeInsetsMake(12, 12, 12, 12);
    self.consoleView.autocorrectionType = UITextAutocorrectionTypeNo;
    self.consoleView.smartQuotesType = UITextSmartQuotesTypeNo;
    [self.view addSubview:self.consoleView];

    self.guestSurfaceView = [[UIView alloc] initWithFrame:CGRectZero];
    self.guestSurfaceView.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestSurfaceView.backgroundColor = UIColor.systemGroupedBackgroundColor;
    self.guestSurfaceView.hidden = YES;
    [self.view addSubview:self.guestSurfaceView];

    UIView* window = [[UIView alloc] initWithFrame:CGRectZero];
    window.translatesAutoresizingMaskIntoConstraints = NO;
    window.backgroundColor = UIColor.secondarySystemGroupedBackgroundColor;
    window.layer.cornerRadius = 18;
    window.layer.cornerCurve = kCACornerCurveContinuous;
    window.layer.shadowColor = UIColor.blackColor.CGColor;
    window.layer.shadowOpacity = 0.18;
    window.layer.shadowRadius = 24;
    window.layer.shadowOffset = CGSizeMake(0, 12);
    [self.guestSurfaceView addSubview:window];

    UIView* titleBar = [[UIView alloc] initWithFrame:CGRectZero];
    titleBar.translatesAutoresizingMaskIntoConstraints = NO;
    titleBar.backgroundColor = UIColor.tertiarySystemGroupedBackgroundColor;
    [window addSubview:titleBar];

    UIStackView* controls = [[UIStackView alloc] initWithFrame:CGRectZero];
    controls.translatesAutoresizingMaskIntoConstraints = NO;
    controls.axis = UILayoutConstraintAxisHorizontal;
    controls.spacing = 8;
    for (UIColor* color in @[UIColor.systemRedColor, UIColor.systemYellowColor,
                             UIColor.systemGreenColor]) {
        UIView* dot = [[UIView alloc] initWithFrame:CGRectZero];
        dot.translatesAutoresizingMaskIntoConstraints = NO;
        dot.backgroundColor = color;
        dot.layer.cornerRadius = 6;
        [controls addArrangedSubview:dot];
        [dot.widthAnchor constraintEqualToConstant:12].active = YES;
        [dot.heightAnchor constraintEqualToConstant:12].active = YES;
    }
    [titleBar addSubview:controls];

    self.guestTitleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.guestTitleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestTitleLabel.font = [UIFont systemFontOfSize:15 weight:UIFontWeightSemibold];
    self.guestTitleLabel.textAlignment = NSTextAlignmentCenter;
    self.guestTitleLabel.textColor = UIColor.labelColor;
    [titleBar addSubview:self.guestTitleLabel];

    self.guestCanvasView = [[UIView alloc] initWithFrame:CGRectZero];
    self.guestCanvasView.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestCanvasView.backgroundColor = UIColor.systemBackgroundColor;
    self.guestCanvasView.clipsToBounds = YES;
    [window addSubview:self.guestCanvasView];

    self.guestEventLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.guestEventLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestEventLabel.font = [UIFont preferredFontForTextStyle:UIFontTextStyleFootnote];
    self.guestEventLabel.textColor = UIColor.secondaryLabelColor;
    self.guestEventLabel.textAlignment = NSTextAlignmentCenter;
    self.guestEventLabel.text = @"UI AppKit renderizzata dal runner AOT";
    [self.guestSurfaceView addSubview:self.guestEventLabel];

    self.activityView = [[UIActivityIndicatorView alloc]
        initWithActivityIndicatorStyle:UIActivityIndicatorViewStyleMedium];
    self.activityView.translatesAutoresizingMaskIntoConstraints = NO;
    self.activityView.color = UIColor.whiteColor;
    [self.consoleView addSubview:self.activityView];

    [NSLayoutConstraint activateConstraints:@[
        [self.consoleView.topAnchor constraintEqualToAnchor:self.view.safeAreaLayoutGuide.topAnchor],
        [self.consoleView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.consoleView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.consoleView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [self.guestSurfaceView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [self.guestSurfaceView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
        [self.guestSurfaceView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [self.guestSurfaceView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [window.centerXAnchor constraintEqualToAnchor:self.guestSurfaceView.centerXAnchor],
        [window.centerYAnchor constraintEqualToAnchor:self.guestSurfaceView.centerYAnchor
                                             constant:-18],
        [window.leadingAnchor constraintGreaterThanOrEqualToAnchor:
            self.guestSurfaceView.safeAreaLayoutGuide.leadingAnchor constant:20],
        [window.trailingAnchor constraintLessThanOrEqualToAnchor:
            self.guestSurfaceView.safeAreaLayoutGuide.trailingAnchor constant:-20],
        [window.widthAnchor constraintEqualToAnchor:self.guestSurfaceView.widthAnchor
                                          multiplier:0.82],
        [window.widthAnchor constraintLessThanOrEqualToConstant:720],
        [window.heightAnchor constraintEqualToAnchor:window.widthAnchor multiplier:0.62],
        [window.heightAnchor constraintLessThanOrEqualToAnchor:
            self.guestSurfaceView.safeAreaLayoutGuide.heightAnchor multiplier:0.72],
        [titleBar.topAnchor constraintEqualToAnchor:window.topAnchor],
        [titleBar.leadingAnchor constraintEqualToAnchor:window.leadingAnchor],
        [titleBar.trailingAnchor constraintEqualToAnchor:window.trailingAnchor],
        [titleBar.heightAnchor constraintEqualToConstant:48],
        [controls.leadingAnchor constraintEqualToAnchor:titleBar.leadingAnchor constant:18],
        [controls.centerYAnchor constraintEqualToAnchor:titleBar.centerYAnchor],
        [self.guestTitleLabel.centerXAnchor constraintEqualToAnchor:titleBar.centerXAnchor],
        [self.guestTitleLabel.centerYAnchor constraintEqualToAnchor:titleBar.centerYAnchor],
        [self.guestTitleLabel.leadingAnchor constraintGreaterThanOrEqualToAnchor:
            controls.trailingAnchor constant:12],
        [self.guestCanvasView.topAnchor constraintEqualToAnchor:titleBar.bottomAnchor],
        [self.guestCanvasView.leadingAnchor constraintEqualToAnchor:window.leadingAnchor],
        [self.guestCanvasView.trailingAnchor constraintEqualToAnchor:window.trailingAnchor],
        [self.guestCanvasView.bottomAnchor constraintEqualToAnchor:window.bottomAnchor],
        [self.guestEventLabel.topAnchor constraintEqualToAnchor:window.bottomAnchor constant:16],
        [self.guestEventLabel.centerXAnchor constraintEqualToAnchor:self.guestSurfaceView.centerXAnchor],
        [self.activityView.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.activityView.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor],
    ]];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    if (self.launched) {
        return;
    }
    self.launched = YES;
    [self.activityView startAnimating];

    self.logSessionID =
        [MOSAICLogManager.sharedManager beginSessionForApp:self.appName
                                                appVersion:self.appVersion
                                          bundleIdentifier:self.bundleIdentifier];

    NSString* bundlePath = self.bundlePath;
    NSString* logSessionID = self.logSessionID;
    __weak __typeof__(self) weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        MOSAICGuestLaunchResult* result =
            MOSAICLaunchGuest(bundlePath, @[], ^(NSString* line) {
                __strong __typeof__(self) strongSelf = weakSelf;
                if (strongSelf == nil) {
                    return;
                }
                [strongSelf handleRunnerOutput:line logSessionID:logSessionID];
            });
        dispatch_async(dispatch_get_main_queue(), ^{
            [MOSAICLogManager.sharedManager endSession:logSessionID
                                               outcome:result.title];
            __strong __typeof__(self) strongSelf = weakSelf;
            if (strongSelf == nil) {
                return;
            }
            [strongSelf.activityView stopAnimating];
            NSString* footer;
            if (result.message.length > 0) {
                footer = [NSString stringWithFormat:
                    @"\n——— %@ (%.2fs) ———\n%@\n",
                    result.title, result.duration, result.message];
            } else {
                footer = [NSString stringWithFormat:
                    @"\n——— %@ (%.2fs) ———\n", result.title, result.duration];
            }
            [MOSAICLogManager.sharedManager appendLine:footer
                                              toSession:logSessionID];
            [strongSelf appendLine:footer];
            if (strongSelf.completionHandler != nil) {
                strongSelf.completionHandler(result);
            }
        });
    });
}

- (void)handleRunnerOutput:(NSString*)output logSessionID:(NSString*)logSessionID {
    NSArray<NSString*>* lines = [output componentsSeparatedByCharactersInSet:
        NSCharacterSet.newlineCharacterSet];
    for (NSString* line in lines) {
        if (line.length == 0) {
            continue;
        }
        static NSString* const marker = @"__MOSAIC_UI__";
        if ([line hasPrefix:marker]) {
            NSData* data = [[line substringFromIndex:marker.length]
                dataUsingEncoding:NSUTF8StringEncoding];
            NSDictionary* state = data != nil
                ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
            if ([state isKindOfClass:NSDictionary.class]) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self presentGuestState:state];
                });
            }
            continue;
        }
        [MOSAICLogManager.sharedManager appendLine:line toSession:logSessionID];
        dispatch_async(dispatch_get_main_queue(), ^{
            [self appendLine:line];
        });
    }
}

- (void)presentGuestState:(NSDictionary*)state {
    if (![state[@"visible"] boolValue]) {
        return;
    }
    self.consoleView.hidden = YES;
    self.guestSurfaceView.hidden = NO;
    [self.activityView stopAnimating];
    self.guestTitleLabel.text = [state[@"title"] isKindOfClass:NSString.class]
        ? state[@"title"] : self.appName;

    for (UIView* view in self.guestCanvasView.subviews) {
        [view removeFromSuperview];
    }
    const CGFloat guestWidth = MAX(1.0, [state[@"width"] doubleValue]);
    const CGFloat guestHeight = MAX(1.0, [state[@"height"] doubleValue]);
    NSArray* views = [state[@"views"] isKindOfClass:NSArray.class] ? state[@"views"] : @[];
    for (NSDictionary* description in views) {
        if (![description isKindOfClass:NSDictionary.class]) {
            continue;
        }
        NSString* type = description[@"type"];
        UIView* nativeView = nil;
        if ([type isEqualToString:@"label"]) {
            UILabel* label = [[UILabel alloc] initWithFrame:CGRectZero];
            label.text = description[@"text"];
            label.font = [UIFont preferredFontForTextStyle:UIFontTextStyleHeadline];
            label.textColor = UIColor.labelColor;
            label.textAlignment = (NSTextAlignment)[description[@"alignment"] integerValue];
            label.numberOfLines = 0;
            nativeView = label;
        } else if ([type isEqualToString:@"button"]) {
            UIButton* button = [UIButton buttonWithType:UIButtonTypeSystem];
            UIButtonConfiguration* configuration =
                [UIButtonConfiguration filledButtonConfiguration];
            configuration.title = description[@"text"] ?: @"Azione";
            configuration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
            button.configuration = configuration;
            [button addTarget:self action:@selector(guestButtonTapped:)
             forControlEvents:UIControlEventPrimaryActionTriggered];
            nativeView = button;
        }
        if (nativeView == nil) {
            continue;
        }
        nativeView.translatesAutoresizingMaskIntoConstraints = NO;
        [self.guestCanvasView addSubview:nativeView];
        const CGFloat x = [description[@"x"] doubleValue] / guestWidth;
        const CGFloat width = [description[@"width"] doubleValue] / guestWidth;
        const CGFloat height = [description[@"height"] doubleValue] / guestHeight;
        const CGFloat top = (guestHeight - [description[@"y"] doubleValue] -
                             [description[@"height"] doubleValue]) / guestHeight;
        [NSLayoutConstraint activateConstraints:@[
            [NSLayoutConstraint constraintWithItem:nativeView
                                         attribute:NSLayoutAttributeLeading
                                         relatedBy:NSLayoutRelationEqual
                                            toItem:self.guestCanvasView
                                         attribute:NSLayoutAttributeTrailing
                                        multiplier:x constant:0],
            [NSLayoutConstraint constraintWithItem:nativeView
                                         attribute:NSLayoutAttributeTop
                                         relatedBy:NSLayoutRelationEqual
                                            toItem:self.guestCanvasView
                                         attribute:NSLayoutAttributeBottom
                                        multiplier:top constant:0],
            [nativeView.widthAnchor constraintEqualToAnchor:self.guestCanvasView.widthAnchor
                                                  multiplier:MAX(0.01, width)],
            [nativeView.heightAnchor constraintEqualToAnchor:self.guestCanvasView.heightAnchor
                                                   multiplier:MAX(0.01, height)],
        ]];
    }
}

- (void)guestButtonTapped:(UIButton*)sender {
    self.guestEventLabel.text = @"Tocco ricevuto da UIKit • canale eventi guest in preparazione";
    UIImpactFeedbackGenerator* feedback = [[UIImpactFeedbackGenerator alloc]
        initWithStyle:UIImpactFeedbackStyleLight];
    [feedback impactOccurred];
}

- (void)appendLine:(NSString*)line {
    if (line.length == 0) {
        return;
    }
    self.consoleView.text = [self.consoleView.text
        stringByAppendingFormat:@"%@\n", line];
    [self.consoleView scrollRangeToVisible:NSMakeRange(self.consoleView.text.length, 0)];
}

- (void)closeTapped {
    [self dismissViewControllerAnimated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
