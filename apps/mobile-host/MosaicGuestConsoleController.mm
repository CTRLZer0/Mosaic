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
                [MOSAICLogManager.sharedManager appendLine:line
                                                  toSession:logSessionID];
                __strong __typeof__(self) strongSelf = weakSelf;
                if (strongSelf == nil) {
                    return;
                }
                dispatch_async(dispatch_get_main_queue(), ^{
                    [strongSelf appendLine:line];
                });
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
