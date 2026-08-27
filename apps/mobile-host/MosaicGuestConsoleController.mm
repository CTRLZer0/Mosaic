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
@property(nonatomic, strong) UIImageView* guestImageView;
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
    self.guestSurfaceView.backgroundColor = UIColor.blackColor;
    self.guestSurfaceView.hidden = YES;
    [self.view addSubview:self.guestSurfaceView];

    self.guestCanvasView = [[UIView alloc] initWithFrame:CGRectZero];
    self.guestCanvasView.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestCanvasView.backgroundColor = UIColor.blackColor;
    self.guestCanvasView.clipsToBounds = YES;
    [self.guestSurfaceView addSubview:self.guestCanvasView];

    // OpenGL guests publish their framebuffer through the runner's shared
    // container.  The image view is edge-to-edge so the guest uses all the
    // available iPad area; no faux macOS title bar or traffic lights are
    // needed because the UINavigationBar already supplies the app title.
    self.guestImageView = [[UIImageView alloc] initWithFrame:CGRectZero];
    self.guestImageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestImageView.contentMode = UIViewContentModeScaleAspectFit;
    self.guestImageView.backgroundColor = UIColor.blackColor;
    self.guestImageView.hidden = YES;
    self.guestImageView.userInteractionEnabled = YES;
    [self.guestCanvasView addSubview:self.guestImageView];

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
        [self.guestCanvasView.topAnchor constraintEqualToAnchor:self.guestSurfaceView.topAnchor],
        [self.guestCanvasView.leadingAnchor constraintEqualToAnchor:self.guestSurfaceView.leadingAnchor],
        [self.guestCanvasView.trailingAnchor constraintEqualToAnchor:self.guestSurfaceView.trailingAnchor],
        [self.guestCanvasView.bottomAnchor constraintEqualToAnchor:self.guestSurfaceView.bottomAnchor],
        [self.guestImageView.topAnchor constraintEqualToAnchor:self.guestCanvasView.topAnchor],
        [self.guestImageView.leadingAnchor constraintEqualToAnchor:self.guestCanvasView.leadingAnchor],
        [self.guestImageView.trailingAnchor constraintEqualToAnchor:self.guestCanvasView.trailingAnchor],
        [self.guestImageView.bottomAnchor constraintEqualToAnchor:self.guestCanvasView.bottomAnchor],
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
        static NSString* const frameMarker = @"__MOSAIC_FRAME__";
        if ([line hasPrefix:frameMarker]) {
            NSString* framePath = [line substringFromIndex:frameMarker.length];
            [self presentGuestFrameAtPath:framePath];
            continue;
        }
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

    for (UIView* view in self.guestCanvasView.subviews) {
        if (view == self.guestImageView) {
            continue;
        }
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
                                         attribute:NSLayoutAttributeWidth
                                        multiplier:x constant:0],
            [NSLayoutConstraint constraintWithItem:nativeView
                                         attribute:NSLayoutAttributeTop
                                         relatedBy:NSLayoutRelationEqual
                                            toItem:self.guestCanvasView
                                         attribute:NSLayoutAttributeHeight
                                        multiplier:top constant:0],
            [nativeView.widthAnchor constraintEqualToAnchor:self.guestCanvasView.widthAnchor
                                                  multiplier:MAX(0.01, width)],
            [nativeView.heightAnchor constraintEqualToAnchor:self.guestCanvasView.heightAnchor
                                                   multiplier:MAX(0.01, height)],
        ]];
    }
}

- (void)presentGuestFrameAtPath:(NSString*)path {
    if (path.length == 0) {
        return;
    }
    NSData* data = [NSData dataWithContentsOfFile:path];
    UIImage* image = data.length > 0 ? [UIImage imageWithData:data scale:1.0] : nil;
    if (image == nil) {
        return;
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        self.consoleView.hidden = YES;
        self.guestSurfaceView.hidden = NO;
        self.guestImageView.image = image;
        self.guestImageView.hidden = NO;
        [self.activityView stopAnimating];
    });
}

- (void)guestButtonTapped:(UIButton*)sender {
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
