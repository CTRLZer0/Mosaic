/*
 * Mosaic — guest crash reporting.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicGuestCrashReporter.h"

#import "MosaicDiagnosticsManager.h"
#import "MosaicLogManager.h"

#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICGuestCrashReporterDidCaptureNotification =
    @"dev.mosaic.guest-crash-reporter.did-capture";
NSString* const MOSAICGuestCrashReporterApplicationNameKey = @"applicationName";
NSString* const MOSAICGuestCrashReporterReportURLKey = @"reportURL";
NSString* const MOSAICGuestCrashReporterReportTextKey = @"reportText";

static NSString* const kFatalSignalMarker = @"[MosaicRunner] guest fatal signal:";
static NSString* const kFaultMarker = @"[MosaicRunner] guest fault signal=";
static NSString* const kBacktraceMarker = @"[MosaicRunner] crash backtrace:";

static NSString* MOSAICFirstLineWithPrefix(NSString* text, NSString* prefix) {
    __block NSString* result = @"";
    [text enumerateLinesUsingBlock:^(NSString* line, BOOL* stop) {
        if ([line hasPrefix:prefix]) {
            result = [line substringFromIndex:prefix.length];
            *stop = YES;
        }
    }];
    return result;
}

static NSString* MOSAICFirstLineContaining(NSString* text, NSString* needle) {
    __block NSString* result = @"";
    [text enumerateLinesUsingBlock:^(NSString* line, BOOL* stop) {
        if ([line containsString:needle]) {
            result = line;
            *stop = YES;
        }
    }];
    return result;
}

static NSString* MOSAICTokenAfter(NSString* line, NSString* token) {
    NSRange start = [line rangeOfString:token];
    if (start.location == NSNotFound) return @"";
    NSUInteger index = NSMaxRange(start);
    if (index >= line.length) return @"";
    NSRange tail = NSMakeRange(index, line.length - index);
    NSRange end = [line rangeOfCharacterFromSet:NSCharacterSet.whitespaceAndNewlineCharacterSet
                                         options:0
                                           range:tail];
    NSUInteger length = end.location == NSNotFound ? line.length - index : end.location - index;
    return [line substringWithRange:NSMakeRange(index, length)];
}

static NSString* MOSAICSanitizedFileComponent(NSString* value) {
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* output = [NSMutableString string];
    for (NSUInteger index = 0; index < value.length; ++index) {
        unichar character = [value characterAtIndex:index];
        [output appendString:[allowed characterIsMember:character]
            ? [NSString stringWithCharacters:&character length:1] : @"-"];
    }
    return output.length > 0 ? output : @"MosaicGuest";
}

static NSString* MOSAICGuestBundleIdentifier(NSString* log) {
    NSString* path = MOSAICFirstLineWithPrefix(log, @"MOSAIC_GUEST_BUNDLE_PATH=");
    NSRange marker = [path rangeOfString:@"/MosaicRunner/bundles/"];
    if (marker.location == NSNotFound) return @"";
    NSString* tail = [path substringFromIndex:NSMaxRange(marker)];
    NSString* bundleDirectory = [tail componentsSeparatedByString:@"/"].firstObject ?: @"";
    NSRange separator = [bundleDirectory rangeOfString:@"--"];
    return separator.location == NSNotFound ? @"" : [bundleDirectory substringToIndex:separator.location];
}

static NSString* MOSAICGuestVersion(NSString* log, NSString* bundleIdentifier) {
    if (bundleIdentifier.length == 0) return @"";
    NSString* path = MOSAICFirstLineWithPrefix(log, @"MOSAIC_GUEST_BUNDLE_PATH=");
    NSString* marker = [bundleIdentifier stringByAppendingString:@"--"];
    NSRange range = [path rangeOfString:marker];
    if (range.location == NSNotFound) return @"";
    NSString* tail = [path substringFromIndex:NSMaxRange(range)];
    NSString* directory = [tail componentsSeparatedByString:@"/"].firstObject ?: @"";
    NSRange dash = [directory rangeOfString:@"-"];
    return dash.location == NSNotFound ? directory : [directory substringToIndex:dash.location];
}

static NSString* MOSAICCrashBacktrace(NSString* log) {
    NSRange marker = [log rangeOfString:kBacktraceMarker];
    if (marker.location == NSNotFound) return @"";
    NSString* tail = [log substringFromIndex:NSMaxRange(marker)];
    NSRange end = [tail rangeOfString:@"[MosaicSys] guest called _exit("];
    if (end.location != NSNotFound) tail = [tail substringToIndex:end.location];
    return [tail stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}

static NSString* MOSAICExceptionType(NSString* signalName) {
    if ([signalName isEqualToString:@"SIGSEGV"] || [signalName isEqualToString:@"SIGBUS"]) {
        return [NSString stringWithFormat:@"EXC_BAD_ACCESS (%@)", signalName];
    }
    if ([signalName isEqualToString:@"SIGILL"]) return @"EXC_BAD_INSTRUCTION (SIGILL)";
    if ([signalName isEqualToString:@"SIGABRT"]) return @"EXC_CRASH (SIGABRT)";
    return signalName.length > 0 ? [NSString stringWithFormat:@"Guest signal (%@)", signalName]
                                 : @"Guest fatal signal";
}

static NSString* MOSAICBuildCrashReport(MOSAICLogSession* session, NSString* log) {
    NSString* faultLine = MOSAICFirstLineContaining(log, kFaultMarker);
    NSString* fatalLine = MOSAICFirstLineContaining(log, kFatalSignalMarker);
    NSString* signalNumber = MOSAICTokenAfter(faultLine, @"signal=");
    NSString* signalName = fatalLine.length > 0
        ? [[fatalLine componentsSeparatedByString:@":"] lastObject].stringByTrimmingCharactersInSet(
              NSCharacterSet.whitespaceAndNewlineCharacterSet)
        : @"";
    NSString* pc = MOSAICTokenAfter(faultLine, @"pc=");
    NSString* address = MOSAICTokenAfter(faultLine, @"addr=");
    NSString* image = MOSAICTokenAfter(faultLine, @"image=");
    NSString* base = MOSAICTokenAfter(faultLine, @"base=");
    NSString* offset = MOSAICTokenAfter(faultLine, @"offset=");
    NSString* nearest = MOSAICTokenAfter(faultLine, @"nearest=");
    NSString* executable = MOSAICFirstLineWithPrefix(log, @"MOSAIC_GUEST_EXECUTABLE_PATH=");
    NSString* slot = MOSAICFirstLineWithPrefix(log, @"MOSAIC_RUNNER_SLOT=");
    NSString* generation = MOSAICFirstLineWithPrefix(log, @"MOSAIC_RUNNER_GENERATION=");
    NSString* bundleIdentifier = MOSAICGuestBundleIdentifier(log);
    NSString* version = MOSAICGuestVersion(log, bundleIdentifier);
    NSString* backtrace = MOSAICCrashBacktrace(log);

    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    formatter.dateFormat = @"yyyy-MM-dd HH:mm:ss.SSS Z";
    NSString* date = [formatter stringFromDate:session.endDate ?: [NSDate date]];

    NSDictionary* info = NSBundle.mainBundle.infoDictionary;
    NSString* mosaicVersion = info[@"CFBundleShortVersionString"] ?: @"unknown";
    NSString* mosaicBuild = info[@"CFBundleVersion"] ?: @"unknown";
    UIDevice* device = UIDevice.currentDevice;

    NSMutableString* report = [NSMutableString string];
    [report appendFormat:@"Process:               %@ [guest]\n", session.appName ?: @"Mosaic Guest"];
    [report appendFormat:@"Path:                  %@\n", executable.length > 0 ? executable : @"<guest executable unavailable>"];
    [report appendFormat:@"Identifier:            %@\n", bundleIdentifier.length > 0 ? bundleIdentifier : @"<unknown>"];
    [report appendFormat:@"Version:               %@\n", version.length > 0 ? version : @"<unknown>"];
    [report appendString:@"Code Type:             ARM-64 (Native)\n"];
    [report appendString:@"Role:                  Mosaic Guest\n"];
    [report appendFormat:@"Parent Process:        MosaicAOTSlot%@\n", slot.length > 0 ? slot : @"?"];
    [report appendString:@"Responsible:           MosaicMobile\n"];
    [report appendFormat:@"Date/Time:             %@\n", date];
    [report appendFormat:@"OS Version:            %@ %@\n", device.systemName, device.systemVersion];
    [report appendFormat:@"Hardware Model:        %@\n", device.model];
    [report appendFormat:@"Mosaic Runtime:        %@ (%@)\n", mosaicVersion, mosaicBuild];
    [report appendFormat:@"Runner Slot:           %@\n", slot.length > 0 ? slot : @"unknown"];
    [report appendFormat:@"Runner Generation:     %@\n", generation.length > 0 ? generation : @"unknown"];
    [report appendString:@"Report Version:        1\n\n"];

    [report appendFormat:@"Exception Type:        %@\n", MOSAICExceptionType(signalName)];
    if (address.length > 0) {
        [report appendFormat:@"Exception Codes:       KERN_INVALID_ADDRESS at %@\n", address];
    }
    [report appendFormat:@"Termination Reason:    SIGNAL %@ %@\n",
        signalNumber.length > 0 ? signalNumber : @"?",
        signalName.length > 0 ? signalName : @"fatal signal"];
    [report appendString:@"Crashed Thread:        Guest faulting thread\n\n"];

    [report appendString:@"Application Specific Information:\n"];
    if (faultLine.length > 0) [report appendFormat:@"%@\n", faultLine];
    if (nearest.length > 0) [report appendFormat:@"Nearest Symbol: %@\n", nearest];
    if (pc.length > 0) [report appendFormat:@"Program Counter: %@\n", pc];
    if (offset.length > 0) [report appendFormat:@"Image Offset: %@\n", offset];
    [report appendString:@"\nGuest Faulting Thread Crashed:\n"];
    [report appendFormat:@"%@\n", backtrace.length > 0 ? backtrace : @"<backtrace unavailable>"];

    [report appendString:@"\nBinary Images:\n"];
    if (image.length > 0) {
        [report appendFormat:@"%@  %@  %@\n", base.length > 0 ? base : @"<unknown-base>", image,
                             offset.length > 0 ? offset : @""];
    } else {
        [report appendString:@"<image information unavailable>\n"];
    }
    [report appendString:@"\n--- Raw Mosaic fatal-signal record ---\n"];
    if (faultLine.length > 0) [report appendFormat:@"%@\n", faultLine];
    if (fatalLine.length > 0) [report appendFormat:@"%@\n", fatalLine];
    return report;
}

@interface MOSAICCrashDetailController : UIViewController
- (instancetype)initWithReportText:(NSString*)reportText applicationName:(NSString*)applicationName;
@end

@implementation MOSAICCrashDetailController {
    NSString* _reportText;
    NSString* _applicationName;
}

- (instancetype)initWithReportText:(NSString*)reportText applicationName:(NSString*)applicationName {
    self = [super initWithNibName:nil bundle:nil];
    if (!self) return nil;
    _reportText = [reportText copy];
    _applicationName = [applicationName copy];
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = [NSString stringWithFormat:@"Report di %@", _applicationName];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone target:self action:@selector(done:)];

    UITextView* textView = [[UITextView alloc] initWithFrame:CGRectZero];
    textView.translatesAutoresizingMaskIntoConstraints = NO;
    textView.editable = NO;
    textView.selectable = YES;
    textView.alwaysBounceVertical = YES;
    textView.backgroundColor = UIColor.systemBackgroundColor;
    textView.textColor = UIColor.labelColor;
    textView.font = [UIFont monospacedSystemFontOfSize:11.0 weight:UIFontWeightRegular];
    textView.text = _reportText;
    textView.textContainerInset = UIEdgeInsetsMake(16.0, 14.0, 16.0, 14.0);
    [self.view addSubview:textView];
    [NSLayoutConstraint activateConstraints:@[
        [textView.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [textView.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [textView.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [textView.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    ]];
}

- (void)done:(id)sender {
    (void)sender;
    [self dismissViewControllerAnimated:YES completion:nil];
}
@end

static UIViewController* _Nullable MOSAICCrashTopViewController(void) {
    UIWindow* selectedWindow = nil;
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:UIWindowScene.class]) continue;
        if (scene.activationState != UISceneActivationStateForegroundActive &&
            scene.activationState != UISceneActivationStateForegroundInactive) continue;
        for (UIWindow* window in ((UIWindowScene*)scene).windows) {
            if (window.isKeyWindow) { selectedWindow = window; break; }
            if (selectedWindow == nil && !window.hidden && window.alpha > 0.01) selectedWindow = window;
        }
        if (selectedWindow.isKeyWindow) break;
    }
    UIViewController* current = selectedWindow.rootViewController;
    while (current.presentedViewController != nil && !current.presentedViewController.isBeingDismissed) {
        current = current.presentedViewController;
    }
    return current;
}

@interface MOSAICGuestCrashReporter ()
@property(nonatomic, assign) BOOL monitoring;
@property(nonatomic) dispatch_queue_t workerQueue;
@property(nonatomic, strong) NSMutableSet<NSString*>* processedSessions;
@end

@implementation MOSAICGuestCrashReporter

+ (void)load {
    [[self sharedReporter] startMonitoring];
}

+ (instancetype)sharedReporter {
    static MOSAICGuestCrashReporter* shared = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ shared = [[MOSAICGuestCrashReporter alloc] init]; });
    return shared;
}

- (instancetype)init {
    self = [super init];
    if (!self) return nil;
    _workerQueue = dispatch_queue_create("dev.mosaic.guest-crash-reporter", DISPATCH_QUEUE_SERIAL);
    _processedSessions = [NSMutableSet set];
    return self;
}

- (void)dealloc {
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)startMonitoring {
    @synchronized (self) {
        if (self.monitoring) return;
        self.monitoring = YES;
    }
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(logSessionDidEnd:)
                                               name:MOSAICLogSessionDidEndNotification
                                             object:nil];
}

- (NSURL*)reportURLForSession:(MOSAICLogSession*)session {
    NSURL* documents = [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory
                                                            inDomains:NSUserDomainMask].firstObject;
    NSURL* directory = [[documents URLByAppendingPathComponent:@"Diagnostics" isDirectory:YES]
        URLByAppendingPathComponent:@"CrashReports" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                           withIntermediateDirectories:YES attributes:nil error:nil];
    NSString* name = [NSString stringWithFormat:@"%@-%@.crash",
        MOSAICSanitizedFileComponent(session.appName ?: @"MosaicGuest"),
        MOSAICSanitizedFileComponent(session.identifier ?: NSUUID.UUID.UUIDString)];
    return [directory URLByAppendingPathComponent:name];
}

- (void)logSessionDidEnd:(NSNotification*)notification {
    MOSAICLogSession* session = [notification.object isKindOfClass:MOSAICLogSession.class]
        ? notification.object : nil;
    if (session == nil || session.logURL == nil) return;

    dispatch_async(self.workerQueue, ^{
        NSString* identifier = session.identifier ?: session.logURL.path;
        if ([self.processedSessions containsObject:identifier]) return;
        [self.processedSessions addObject:identifier];

        NSError* readError = nil;
        NSString* log = [NSString stringWithContentsOfURL:session.logURL
                                                  encoding:NSUTF8StringEncoding
                                                     error:&readError];
        if (log.length == 0 || readError != nil) return;
        if (![log containsString:kFatalSignalMarker] && ![log containsString:kFaultMarker]) return;

        NSString* report = MOSAICBuildCrashReport(session, log);
        NSURL* reportURL = [self reportURLForSession:session];
        NSError* writeError = nil;
        if (![report writeToURL:reportURL atomically:YES encoding:NSUTF8StringEncoding error:&writeError]) {
            NSLog(@"[MosaicCrashReporter] failed to write report: %@", writeError);
            return;
        }

        NSString* appName = session.appName.length > 0 ? session.appName : @"L'app guest";
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"Crash guest catturato: %@ · %@", appName, reportURL.lastPathComponent]];

        dispatch_async(dispatch_get_main_queue(), ^{
            NSDictionary* userInfo = @{
                MOSAICGuestCrashReporterApplicationNameKey : appName,
                MOSAICGuestCrashReporterReportURLKey : reportURL,
                MOSAICGuestCrashReporterReportTextKey : report,
            };
            [NSNotificationCenter.defaultCenter
                postNotificationName:MOSAICGuestCrashReporterDidCaptureNotification
                              object:self userInfo:userInfo];
            [self presentCrashForApplication:appName reportText:report reportURL:reportURL];
        });
    });
}

- (void)presentCrashForApplication:(NSString*)appName
                        reportText:(NSString*)reportText
                         reportURL:(NSURL*)reportURL {
    if (getenv("MOSAIC_SUPPRESS_CRASH_REPORTER_UI") != NULL) return;
    UIViewController* presenter = MOSAICCrashTopViewController();
    if (presenter == nil || presenter.view.window == nil) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.35 * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
            UIViewController* retry = MOSAICCrashTopViewController();
            if (retry != nil && retry.view.window != nil) {
                [self presentCrashForApplication:appName reportText:reportText reportURL:reportURL];
            }
        });
        return;
    }

    NSString* title = [NSString stringWithFormat:@"“%@” si è chiusa inaspettatamente", appName];
    UIAlertController* alert = [UIAlertController alertControllerWithTitle:title
        message:@"Mosaic ha salvato un report del crash. Puoi visualizzarlo, copiarlo o condividerlo."
        preferredStyle:UIAlertControllerStyleAlert];

    [alert addAction:[UIAlertAction actionWithTitle:@"Mostra dettagli"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
            MOSAICCrashDetailController* details = [[MOSAICCrashDetailController alloc]
                initWithReportText:reportText applicationName:appName];
            UINavigationController* navigation = [[UINavigationController alloc]
                initWithRootViewController:details];
            navigation.modalPresentationStyle = UIModalPresentationFormSheet;
            [MOSAICCrashTopViewController() presentViewController:navigation animated:YES completion:nil];
        }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"Copia report"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
            UIPasteboard.generalPasteboard.string = reportText;
        }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"Condividi…"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
            UIViewController* sharePresenter = MOSAICCrashTopViewController();
            if (sharePresenter == nil) return;
            UIActivityViewController* share = [[UIActivityViewController alloc]
                initWithActivityItems:@[ reportURL ] applicationActivities:nil];
            UIPopoverPresentationController* popover = share.popoverPresentationController;
            if (popover != nil) {
                popover.sourceView = sharePresenter.view;
                popover.sourceRect = CGRectMake(CGRectGetMidX(sharePresenter.view.bounds),
                                                CGRectGetMidY(sharePresenter.view.bounds), 1.0, 1.0);
                popover.permittedArrowDirections = 0;
            }
            [sharePresenter presentViewController:share animated:YES completion:nil];
        }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"Chiudi"
        style:UIAlertActionStyleCancel handler:nil]];
    [presenter presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
