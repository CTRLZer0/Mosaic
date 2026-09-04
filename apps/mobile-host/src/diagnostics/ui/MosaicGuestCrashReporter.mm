/*
 * Mosaic — guest crash reporting.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicGuestCrashReporter.h"

#import "MosaicDiagnosticsManager.h"
#import "MosaicLogManager.h"

#import <UIKit/UIKit.h>
#include <stdlib.h>

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICGuestCrashReporterDidCaptureNotification =
    @"dev.mosaic.guest-crash-reporter.did-capture";
NSString* const MOSAICGuestCrashReporterApplicationNameKey = @"applicationName";
NSString* const MOSAICGuestCrashReporterReportURLKey = @"reportURL";
NSString* const MOSAICGuestCrashReporterReportTextKey = @"reportText";

static NSString* const kFatalSignalMarker = @"[MosaicRunner] guest fatal signal:";
static NSString* const kFaultMarker = @"[MosaicRunner] guest fault signal=";
static NSString* const kBacktraceMarker = @"[MosaicRunner] crash backtrace:";

static NSString* MOSAICLineContaining(NSString* text, NSString* needle) {
    __block NSString* result = @"";
    [text enumerateLinesUsingBlock:^(NSString* line, BOOL* stop) {
        if ([line containsString:needle]) {
            result = line;
            *stop = YES;
        }
    }];
    return result;
}

static NSString* MOSAICValueForLinePrefix(NSString* text, NSString* prefix) {
    __block NSString* result = @"";
    [text enumerateLinesUsingBlock:^(NSString* line, BOOL* stop) {
        if ([line hasPrefix:prefix]) {
            result = [[line substringFromIndex:prefix.length]
                stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
            *stop = YES;
        }
    }];
    return result;
}

static NSString* MOSAICTokenAfter(NSString* line, NSString* token) {
    NSRange marker = [line rangeOfString:token];
    if (marker.location == NSNotFound) return @"";
    NSUInteger start = NSMaxRange(marker);
    if (start >= line.length) return @"";
    NSRange searchRange = NSMakeRange(start, line.length - start);
    NSRange end = [line rangeOfCharacterFromSet:NSCharacterSet.whitespaceAndNewlineCharacterSet
                                         options:0 range:searchRange];
    NSUInteger length = end.location == NSNotFound ? line.length - start : end.location - start;
    return [line substringWithRange:NSMakeRange(start, length)];
}

static NSString* MOSAICSafeFilename(NSString* input) {
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* output = [NSMutableString string];
    for (NSUInteger i = 0; i < input.length; ++i) {
        unichar character = [input characterAtIndex:i];
        if ([allowed characterIsMember:character]) {
            [output appendFormat:@"%C", character];
        } else {
            [output appendString:@"-"];
        }
    }
    return output.length > 0 ? output : @"MosaicGuest";
}

static NSString* MOSAICBundleIdentifierFromLog(NSString* log) {
    NSString* path = MOSAICValueForLinePrefix(log, @"MOSAIC_GUEST_BUNDLE_PATH=");
    NSRange bundles = [path rangeOfString:@"/MosaicRunner/bundles/"];
    if (bundles.location == NSNotFound) return @"";
    NSString* tail = [path substringFromIndex:NSMaxRange(bundles)];
    NSString* directory = [tail componentsSeparatedByString:@"/"].firstObject ?: @"";
    NSRange separator = [directory rangeOfString:@"--"];
    if (separator.location == NSNotFound) return @"";
    return [directory substringToIndex:separator.location];
}

static NSString* MOSAICVersionFromLog(NSString* log, NSString* bundleIdentifier) {
    if (bundleIdentifier.length == 0) return @"";
    NSString* path = MOSAICValueForLinePrefix(log, @"MOSAIC_GUEST_BUNDLE_PATH=");
    NSString* markerText = [bundleIdentifier stringByAppendingString:@"--"];
    NSRange marker = [path rangeOfString:markerText];
    if (marker.location == NSNotFound) return @"";
    NSString* tail = [path substringFromIndex:NSMaxRange(marker)];
    NSString* directory = [tail componentsSeparatedByString:@"/"].firstObject ?: @"";
    NSRange dash = [directory rangeOfString:@"-"];
    return dash.location == NSNotFound ? directory : [directory substringToIndex:dash.location];
}

static NSString* MOSAICSignalName(NSString* fatalLine) {
    NSRange marker = [fatalLine rangeOfString:kFatalSignalMarker];
    if (marker.location == NSNotFound) return @"";
    return [[fatalLine substringFromIndex:NSMaxRange(marker)]
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}

static NSString* MOSAICBacktraceFromLog(NSString* log) {
    NSRange marker = [log rangeOfString:kBacktraceMarker];
    if (marker.location == NSNotFound) return @"";
    NSString* tail = [log substringFromIndex:NSMaxRange(marker)];
    NSRange end = [tail rangeOfString:@"[MosaicSys] guest called _exit("];
    if (end.location != NSNotFound) tail = [tail substringToIndex:end.location];
    return [tail stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}

static NSString* MOSAICExceptionType(NSString* signal) {
    if ([signal isEqualToString:@"SIGSEGV"] || [signal isEqualToString:@"SIGBUS"])
        return [NSString stringWithFormat:@"EXC_BAD_ACCESS (%@)", signal];
    if ([signal isEqualToString:@"SIGILL"]) return @"EXC_BAD_INSTRUCTION (SIGILL)";
    if ([signal isEqualToString:@"SIGABRT"]) return @"EXC_CRASH (SIGABRT)";
    return signal.length > 0 ? [NSString stringWithFormat:@"Guest signal (%@)", signal]
                             : @"Guest fatal signal";
}

static NSString* MOSAICBuildCrashReport(MOSAICLogSession* session, NSString* log) {
    NSString* faultLine = MOSAICLineContaining(log, kFaultMarker);
    NSString* fatalLine = MOSAICLineContaining(log, kFatalSignalMarker);
    NSString* signal = MOSAICSignalName(fatalLine);
    NSString* signalNumber = MOSAICTokenAfter(faultLine, @"signal=");
    NSString* pc = MOSAICTokenAfter(faultLine, @"pc=");
    NSString* address = MOSAICTokenAfter(faultLine, @"addr=");
    NSString* image = MOSAICTokenAfter(faultLine, @"image=");
    NSString* base = MOSAICTokenAfter(faultLine, @"base=");
    NSString* offset = MOSAICTokenAfter(faultLine, @"offset=");
    NSString* nearest = MOSAICTokenAfter(faultLine, @"nearest=");
    NSString* executable = MOSAICValueForLinePrefix(log, @"MOSAIC_GUEST_EXECUTABLE_PATH=");
    NSString* slot = MOSAICValueForLinePrefix(log, @"MOSAIC_RUNNER_SLOT=");
    NSString* generation = MOSAICValueForLinePrefix(log, @"MOSAIC_RUNNER_GENERATION=");
    NSString* bundleIdentifier = MOSAICBundleIdentifierFromLog(log);
    NSString* version = MOSAICVersionFromLog(log, bundleIdentifier);
    NSString* backtrace = MOSAICBacktraceFromLog(log);

    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    formatter.dateFormat = @"yyyy-MM-dd HH:mm:ss.SSS Z";
    NSString* date = [formatter stringFromDate:session.endDate ?: [NSDate date]];
    NSDictionary* bundleInfo = NSBundle.mainBundle.infoDictionary;
    NSString* mosaicVersion = bundleInfo[@"CFBundleShortVersionString"] ?: @"unknown";
    NSString* mosaicBuild = bundleInfo[@"CFBundleVersion"] ?: @"unknown";
    UIDevice* device = UIDevice.currentDevice;

    NSMutableString* report = [NSMutableString stringWithString:
        @"Mosaic Guest Crash Report (Apple-style)\n\n"];
    [report appendFormat:@"Process:               %@ [guest]\n", session.appName ?: @"Mosaic Guest"];
    [report appendFormat:@"Path:                  %@\n", executable.length ? executable : @"<unavailable>"];
    [report appendFormat:@"Identifier:            %@\n", bundleIdentifier.length ? bundleIdentifier : @"<unknown>"];
    [report appendFormat:@"Version:               %@\n", version.length ? version : @"<unknown>"];
    [report appendString:@"Code Type:             ARM-64 (Native)\n"];
    [report appendString:@"Role:                  Mosaic Guest\n"];
    [report appendFormat:@"Parent Process:        MosaicAOTSlot%@\n", slot.length ? slot : @"?"];
    [report appendString:@"Responsible:           MosaicMobile\n"];
    [report appendFormat:@"Date/Time:             %@\n", date];
    [report appendFormat:@"OS Version:            %@ %@\n", device.systemName, device.systemVersion];
    [report appendFormat:@"Hardware Model:        %@\n", device.model];
    [report appendFormat:@"Mosaic Runtime:        %@ (%@)\n", mosaicVersion, mosaicBuild];
    [report appendFormat:@"Runner Slot:           %@\n", slot.length ? slot : @"unknown"];
    [report appendFormat:@"Runner Generation:     %@\n", generation.length ? generation : @"unknown"];
    [report appendString:@"Report Version:        1\n\n"];

    [report appendFormat:@"Exception Type:        %@\n", MOSAICExceptionType(signal)];
    if (address.length) [report appendFormat:@"Exception Codes:       KERN_INVALID_ADDRESS at %@\n", address];
    [report appendFormat:@"Termination Reason:    SIGNAL %@ %@\n",
        signalNumber.length ? signalNumber : @"?", signal.length ? signal : @"fatal signal"];
    [report appendString:@"Crashed Thread:        Guest faulting thread\n\n"];
    [report appendString:@"Application Specific Information:\n"];
    if (faultLine.length) [report appendFormat:@"%@\n", faultLine];
    if (nearest.length) [report appendFormat:@"Nearest Symbol: %@\n", nearest];
    if (pc.length) [report appendFormat:@"Program Counter: %@\n", pc];
    if (offset.length) [report appendFormat:@"Image Offset: %@\n", offset];

    [report appendString:@"\nGuest Faulting Thread Crashed:\n"];
    [report appendFormat:@"%@\n", backtrace.length ? backtrace : @"<backtrace unavailable>"];
    [report appendString:@"\nBinary Images:\n"];
    if (image.length) {
        [report appendFormat:@"%@  %@  %@\n", base.length ? base : @"<unknown-base>", image,
                             offset.length ? offset : @""];
    } else {
        [report appendString:@"<image information unavailable>\n"];
    }
    [report appendString:@"\n--- Raw Mosaic fatal-signal record ---\n"];
    if (faultLine.length) [report appendFormat:@"%@\n", faultLine];
    if (fatalLine.length) [report appendFormat:@"%@\n", fatalLine];
    return report;
}

@interface MOSAICCrashDetailController : UIViewController
- (instancetype)initWithReport:(NSString*)report applicationName:(NSString*)applicationName;
@end

@implementation MOSAICCrashDetailController {
    NSString* _report;
    NSString* _applicationName;
}

- (instancetype)initWithReport:(NSString*)report applicationName:(NSString*)applicationName {
    self = [super initWithNibName:nil bundle:nil];
    if (!self) return nil;
    _report = [report copy];
    _applicationName = [applicationName copy];
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.title = [NSString stringWithFormat:@"Report di %@", _applicationName];
    self.view.backgroundColor = UIColor.systemBackgroundColor;
    self.navigationItem.rightBarButtonItem = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone target:self action:@selector(close:)];

    UITextView* text = [[UITextView alloc] initWithFrame:CGRectZero];
    text.translatesAutoresizingMaskIntoConstraints = NO;
    text.editable = NO;
    text.selectable = YES;
    text.alwaysBounceVertical = YES;
    text.backgroundColor = UIColor.systemBackgroundColor;
    text.textColor = UIColor.labelColor;
    text.font = [UIFont monospacedSystemFontOfSize:11.0 weight:UIFontWeightRegular];
    text.text = _report;
    text.textContainerInset = UIEdgeInsetsMake(16.0, 14.0, 16.0, 14.0);
    [self.view addSubview:text];
    [NSLayoutConstraint activateConstraints:@[
        [text.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [text.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [text.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [text.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    ]];
}

- (void)close:(id)sender {
    (void)sender;
    [self dismissViewControllerAnimated:YES completion:nil];
}
@end

static UIViewController* _Nullable MOSAICTopCrashPresenter(void) {
    UIWindow* selected = nil;
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:UIWindowScene.class]) continue;
        if (scene.activationState != UISceneActivationStateForegroundActive &&
            scene.activationState != UISceneActivationStateForegroundInactive) continue;
        for (UIWindow* window in ((UIWindowScene*)scene).windows) {
            if (window.isKeyWindow) { selected = window; break; }
            if (selected == nil && !window.hidden && window.alpha > 0.01) selected = window;
        }
        if (selected.isKeyWindow) break;
    }

    UIViewController* current = selected.rootViewController;
    while (current != nil) {
        UIViewController* next = nil;
        if (current.presentedViewController != nil && !current.presentedViewController.isBeingDismissed) {
            next = current.presentedViewController;
        } else if ([current isKindOfClass:UINavigationController.class]) {
            next = ((UINavigationController*)current).visibleViewController;
        } else if ([current isKindOfClass:UITabBarController.class]) {
            next = ((UITabBarController*)current).selectedViewController;
        } else if ([current isKindOfClass:UISplitViewController.class]) {
            next = ((UISplitViewController*)current).viewControllers.lastObject;
        }
        if (next == nil || next == current) break;
        current = next;
    }
    return current;
}

@interface MOSAICGuestCrashReporter ()
@property(nonatomic, assign) BOOL monitoring;
@property(nonatomic) dispatch_queue_t workerQueue;
@property(nonatomic, strong) NSMutableSet<NSString*>* processedSessions;
@property(nonatomic, copy, nullable) NSString* pendingApplicationName;
@property(nonatomic, copy, nullable) NSString* pendingReportText;
@property(nonatomic, strong, nullable) NSURL* pendingReportURL;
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

- (void)startMonitoring {
    @synchronized (self) {
        if (self.monitoring) return;
        self.monitoring = YES;
    }
    NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
    [center addObserver:self selector:@selector(logSessionDidEnd:)
                   name:MOSAICLogSessionDidEndNotification object:nil];
    [center addObserver:self selector:@selector(applicationDidBecomeActive:)
                   name:UIApplicationDidBecomeActiveNotification object:nil];
}

- (NSURL*)reportURLForSession:(MOSAICLogSession*)session {
    NSURL* documents = [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory
                                                            inDomains:NSUserDomainMask].firstObject;
    NSURL* directory = [[documents URLByAppendingPathComponent:@"Diagnostics" isDirectory:YES]
        URLByAppendingPathComponent:@"CrashReports" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                           withIntermediateDirectories:YES attributes:nil error:nil];
    NSString* filename = [NSString stringWithFormat:@"%@-%@.crash",
        MOSAICSafeFilename(session.appName ?: @"MosaicGuest"),
        MOSAICSafeFilename(session.identifier ?: NSUUID.UUID.UUIDString)];
    return [directory URLByAppendingPathComponent:filename];
}

- (void)logSessionDidEnd:(NSNotification*)notification {
    MOSAICLogSession* session = [notification.object isKindOfClass:MOSAICLogSession.class]
        ? (MOSAICLogSession*)notification.object : nil;
    if (session == nil || session.logURL == nil) return;

    dispatch_async(self.workerQueue, ^{
        NSString* identifier = session.identifier ?: session.logURL.path;
        if ([self.processedSessions containsObject:identifier]) return;

        NSError* error = nil;
        NSString* log = [NSString stringWithContentsOfURL:session.logURL
                                                  encoding:NSUTF8StringEncoding error:&error];
        if (error != nil || log.length == 0) return;
        if (![log containsString:kFatalSignalMarker] && ![log containsString:kFaultMarker]) return;
        [self.processedSessions addObject:identifier];

        NSString* report = MOSAICBuildCrashReport(session, log);
        NSURL* reportURL = [self reportURLForSession:session];
        if (![report writeToURL:reportURL atomically:YES encoding:NSUTF8StringEncoding error:&error]) {
            NSLog(@"[MosaicCrashReporter] report write failed: %@", error);
            return;
        }

        NSString* appName = session.appName.length ? session.appName : @"Applicazione guest";
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"Crash guest catturato: %@ · %@", appName,
                                       reportURL.lastPathComponent]];

        dispatch_async(dispatch_get_main_queue(), ^{
            self.pendingApplicationName = appName;
            self.pendingReportText = report;
            self.pendingReportURL = reportURL;
            [NSNotificationCenter.defaultCenter
                postNotificationName:MOSAICGuestCrashReporterDidCaptureNotification object:self
                userInfo:@{
                    MOSAICGuestCrashReporterApplicationNameKey : appName,
                    MOSAICGuestCrashReporterReportURLKey : reportURL,
                    MOSAICGuestCrashReporterReportTextKey : report,
                }];
            [self presentPendingCrashIfPossible];
        });
    });
}

- (void)applicationDidBecomeActive:(NSNotification*)notification {
    (void)notification;
    [self presentPendingCrashIfPossible];
}

- (void)presentPendingCrashIfPossible {
    if (getenv("MOSAIC_SUPPRESS_CRASH_REPORTER_UI") != NULL) return;
    if (self.pendingApplicationName.length == 0 || self.pendingReportText.length == 0 ||
        self.pendingReportURL == nil) return;
    if (UIApplication.sharedApplication.applicationState != UIApplicationStateActive) return;

    UIViewController* presenter = MOSAICTopCrashPresenter();
    if (presenter == nil || presenter.view.window == nil) return;

    NSString* appName = self.pendingApplicationName;
    NSString* reportText = self.pendingReportText;
    NSURL* reportURL = self.pendingReportURL;
    self.pendingApplicationName = nil;
    self.pendingReportText = nil;
    self.pendingReportURL = nil;

    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:[NSString stringWithFormat:@"“%@” si è chiusa inaspettatamente", appName]
        message:@"Mosaic ha salvato un report del crash. Puoi visualizzarlo, copiarlo o condividerlo."
        preferredStyle:UIAlertControllerStyleAlert];

    [alert addAction:[UIAlertAction actionWithTitle:@"Mostra dettagli"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
            dispatch_async(dispatch_get_main_queue(), ^{
                UIViewController* target = MOSAICTopCrashPresenter();
                if (target == nil) return;
                MOSAICCrashDetailController* details = [[MOSAICCrashDetailController alloc]
                    initWithReport:reportText applicationName:appName];
                UINavigationController* navigation = [[UINavigationController alloc]
                    initWithRootViewController:details];
                navigation.modalPresentationStyle = UIModalPresentationFormSheet;
                [target presentViewController:navigation animated:YES completion:nil];
            });
        }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"Copia report"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
            UIPasteboard.generalPasteboard.string = reportText;
        }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"Condividi…"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
            dispatch_async(dispatch_get_main_queue(), ^{
                UIViewController* target = MOSAICTopCrashPresenter();
                if (target == nil) return;
                UIActivityViewController* share = [[UIActivityViewController alloc]
                    initWithActivityItems:@[ reportURL ] applicationActivities:nil];
                if (share.popoverPresentationController != nil) {
                    share.popoverPresentationController.sourceView = target.view;
                    share.popoverPresentationController.sourceRect = CGRectMake(
                        CGRectGetMidX(target.view.bounds), CGRectGetMidY(target.view.bounds), 1.0, 1.0);
                    share.popoverPresentationController.permittedArrowDirections = 0;
                }
                [target presentViewController:share animated:YES completion:nil];
            });
        }]];

    [alert addAction:[UIAlertAction actionWithTitle:@"Chiudi"
        style:UIAlertActionStyleCancel handler:nil]];
    [presenter presentViewController:alert animated:YES completion:nil];
}

@end

NS_ASSUME_NONNULL_END
