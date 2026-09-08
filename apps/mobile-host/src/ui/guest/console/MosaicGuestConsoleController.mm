#import "MosaicGuestConsoleController.h"

#import "MosaicGuestInputView.h"
#import "MosaicInputTransport.h"
#import "MosaicLaunch.h"
#import "MosaicLogManager.h"
#import "MosaicMetalSurfaceView.h"
#import "MosaicLocalization.h"

#include <mosaic/runtime/InputGeometry.h>
#include <stdlib.h>

NS_ASSUME_NONNULL_BEGIN

static NSURL* MOSAICAutomationGuestLogURL(void) {
    const char* rawRunID = getenv("MOSAIC_AUTOTEST_RUN_ID");
    if (rawRunID == NULL || rawRunID[0] == '\0') return nil;
    NSString* runID = [NSString stringWithUTF8String:rawRunID];
    if (runID.length == 0) return nil;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString string];
    for (NSUInteger index = 0; index < runID.length; ++index) {
        unichar character = [runID characterAtIndex:index];
        if ([allowed characterIsMember:character]) [safe appendFormat:@"%C", character];
    }
    if (safe.length == 0) return nil;
    NSURL* documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
    NSURL* directory = [documents URLByAppendingPathComponent:@"Automation" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                            withIntermediateDirectories:YES attributes:nil error:nil];
    return [directory URLByAppendingPathComponent:
        [safe stringByAppendingString:@"-guest.log"]];
}

static BOOL MOSAICAutomationMatchesBundleIdentifier(NSString* bundleIdentifier) {
    const char* rawTarget = getenv("MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER");
    if (rawTarget == NULL || rawTarget[0] == '\0') return YES;
    NSString* target = [NSString stringWithUTF8String:rawTarget];
    if (target.length == 0) return YES;
    return bundleIdentifier.length > 0 && [bundleIdentifier isEqualToString:target];
}

static void MOSAICAppendAutomationGuestLog(NSString* text) {
    if (text.length == 0) return;
    NSURL* url = MOSAICAutomationGuestLogURL();
    if (url == nil) return;
    @synchronized (MosaicGuestConsoleController.class) {
        if (![NSFileManager.defaultManager fileExistsAtPath:url.path]) {
            [NSFileManager.defaultManager createFileAtPath:url.path contents:nil attributes:nil];
        }
        NSFileHandle* handle = [NSFileHandle fileHandleForWritingToURL:url error:nil];
        if (handle == nil) return;
        @try {
            [handle seekToEndOfFile];
            NSString* record = [text hasSuffix:@"\n"] ? text : [text stringByAppendingString:@"\n"];
            [handle writeData:[record dataUsingEncoding:NSUTF8StringEncoding]];
            [handle synchronizeFile];
            [handle closeFile];
        } @catch (__unused NSException* exception) {
            [handle closeFile];
        }
    }
}

@interface MosaicGuestConsoleController ()
@property(nonatomic, copy) NSString* bundlePath;
@property(nonatomic, copy) NSString* appName;
@property(nonatomic, copy, nullable) NSString* appVersion;
@property(nonatomic, copy, nullable) NSString* bundleIdentifier;
@property(nonatomic, strong) UITextView* consoleView;
@property(nonatomic, strong) UIActivityIndicatorView* activityView;
@property(nonatomic, strong) UIView* guestSurfaceView;
@property(nonatomic, strong) UIView* guestCanvasView;
@property(nonatomic, strong) MosaicMetalSurfaceView* guestMetalView;
@property(nonatomic, strong) MosaicGuestInputView* guestImageView;
@property(nonatomic, strong) UIButton* guestCloseButton;
@property(nonatomic, assign) BOOL launched;
@property(nonatomic, copy, nullable) NSString* logSessionID;
@property(nonatomic, copy, nullable) NSString* guestInputKey;
@property(nonatomic, assign) CGSize guestLogicalSize;
@property(nonatomic, assign) BOOL guestPointerSequenceActive;
// Metal guests can emit a drawable for every display refresh.  Keep only the
// newest surface and pace presentation on the host main queue so a busy Qt
// renderer cannot starve Mosaic's desktop event loop.
@property(nonatomic, assign) uint32_t pendingMetalSurfaceID;
@property(nonatomic, assign) NSUInteger pendingMetalSurfaceWidth;
@property(nonatomic, assign) NSUInteger pendingMetalSurfaceHeight;
@property(nonatomic, copy, nullable) NSString* pendingMetalInputKey;
@property(nonatomic, assign) BOOL metalSurfacePresentationScheduled;
@property(nonatomic, assign) CFTimeInterval metalSurfaceNextPresentationTime;
// Cocoa/AppKit guests can publish many window snapshots while constructing a
// complex UI. Keep only the newest snapshot and pace UIKit application so a
// burst of __MOSAIC_UI__ records cannot monopolize Mosaic's main queue.
@property(nonatomic, copy, nullable) NSDictionary* pendingGuestState;
@property(nonatomic, assign) BOOL guestStatePresentationScheduled;
@property(nonatomic, assign) CFTimeInterval guestStateNextPresentationTime;
- (void)enqueueGuestState:(NSDictionary*)state;
- (void)flushPendingGuestState;
- (void)presentGuestMetalSurfaceWithID:(uint32_t)surfaceID
                                 width:(NSUInteger)width
                                height:(NSUInteger)height
                              inputKey:(NSString*)inputKey;
- (void)flushPendingMetalSurface;
- (void)sendGuestMouseEvent:(MOSAICGuestInputKind)kind point:(CGPoint)point
                    buttons:(NSUInteger)buttons button:(NSInteger)button;
- (void)sendGuestKeyEvent:(MOSAICGuestInputKind)kind keyCode:(NSUInteger)keyCode
               characters:(NSString*)characters modifiers:(NSUInteger)modifiers
                 isRepeat:(BOOL)isRepeat;
- (void)sendGuestScrollEventAtPoint:(CGPoint)point deltaX:(CGFloat)deltaX
                             deltaY:(CGFloat)deltaY;
- (BOOL)convertGuestPoint:(CGPoint)point clampOutside:(BOOL)clampOutside
                toLogical:(CGPoint*)logical;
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
        _launchArguments = @[];
        _guestLogicalSize = CGSizeMake(1400.0, 900.0);
    }
    return self;
}

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = UIColor.blackColor;
    self.title = self.appName.length > 0 ? self.appName : MOSAICL(@"ui.guest_console.guest");

    UIBarButtonItem* close = [[UIBarButtonItem alloc]
        initWithBarButtonSystemItem:UIBarButtonSystemItemDone target:self action:@selector(closeTapped)];
    self.navigationItem.rightBarButtonItem = close;

    self.consoleView = [[UITextView alloc] initWithFrame:CGRectZero];
    self.consoleView.translatesAutoresizingMaskIntoConstraints = NO;
    self.consoleView.backgroundColor = UIColor.blackColor;
    self.consoleView.textColor = UIColor.whiteColor;
    self.consoleView.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular];
    self.consoleView.editable = NO;
    // This is a live diagnostic surface, not an editor. Selection keeps
    // TextKit selection/layout state alive while the background runner is
    // replacing the bounded tail and has caused UIKit crashes during scroll.
    self.consoleView.selectable = NO;
    self.consoleView.alwaysBounceVertical = YES;
    self.consoleView.textContainerInset = UIEdgeInsetsMake(12, 12, 12, 12);
    self.consoleView.autocorrectionType = UITextAutocorrectionTypeNo;
    self.consoleView.smartQuotesType = UITextSmartQuotesTypeNo;
    [self.view addSubview:self.consoleView];

    self.guestSurfaceView = [[UIView alloc] initWithFrame:CGRectZero];
    self.guestSurfaceView.translatesAutoresizingMaskIntoConstraints = NO;
    UIColor* guestBackground = [UIColor colorWithRed:0.043 green:0.043 blue:0.055 alpha:1.0];
    self.guestSurfaceView.backgroundColor = guestBackground;
    self.guestSurfaceView.hidden = YES;
    [self.view addSubview:self.guestSurfaceView];

    self.guestCanvasView = [[UIView alloc] initWithFrame:CGRectZero];
    self.guestCanvasView.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestCanvasView.backgroundColor = guestBackground;
    self.guestCanvasView.clipsToBounds = YES;
    [self.guestSurfaceView addSubview:self.guestCanvasView];

    self.guestMetalView = [[MosaicMetalSurfaceView alloc] initWithFrame:CGRectZero];
    self.guestMetalView.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestMetalView.hidden = YES;
    [self.guestCanvasView addSubview:self.guestMetalView];

    self.guestImageView = [[MosaicGuestInputView alloc] initWithFrame:CGRectZero];
    self.guestImageView.translatesAutoresizingMaskIntoConstraints = NO;
    self.guestImageView.contentMode = UIViewContentModeScaleAspectFit;
    self.guestImageView.opaque = NO;
    self.guestImageView.layer.opaque = NO;
    self.guestImageView.backgroundColor = UIColor.clearColor;
    self.guestImageView.layer.magnificationFilter = @"linear";
    self.guestImageView.layer.minificationFilter = @"linear";
    self.guestImageView.hidden = YES;
    self.guestImageView.userInteractionEnabled = YES;
    __weak __typeof__(self) weakSelf = self;
    self.guestImageView.mouseHandler = ^(MOSAICGuestInputKind kind, CGPoint point,
                                         NSUInteger buttons, NSInteger button) {
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf != nil) [strongSelf sendGuestMouseEvent:kind point:point buttons:buttons button:button];
    };
    self.guestImageView.keyHandler = ^(MOSAICGuestInputKind kind, NSUInteger keyCode,
                                       NSString* characters, NSUInteger modifiers,
                                       BOOL isRepeat) {
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf != nil) {
            [strongSelf sendGuestKeyEvent:kind keyCode:keyCode characters:characters
                                modifiers:modifiers isRepeat:isRepeat];
        }
    };
    self.guestImageView.scrollHandler = ^(CGPoint point, CGFloat deltaX, CGFloat deltaY) {
        __strong __typeof__(weakSelf) strongSelf = weakSelf;
        if (strongSelf != nil) [strongSelf sendGuestScrollEventAtPoint:point deltaX:deltaX deltaY:deltaY];
    };
    [self.guestCanvasView addSubview:self.guestImageView];

    self.guestCloseButton = [UIButton buttonWithType:UIButtonTypeSystem];
    self.guestCloseButton.translatesAutoresizingMaskIntoConstraints = NO;
    if (@available(iOS 13.0, *)) {
        [self.guestCloseButton setImage:[UIImage systemImageNamed:@"xmark"] forState:UIControlStateNormal];
    } else {
        [self.guestCloseButton setTitle:MOSAICL(@"guest.console.text") forState:UIControlStateNormal];
    }
    self.guestCloseButton.tintColor = UIColor.whiteColor;
    self.guestCloseButton.backgroundColor = [UIColor colorWithWhite:0.08 alpha:0.90];
    self.guestCloseButton.layer.cornerRadius = 22.0;
    self.guestCloseButton.layer.masksToBounds = YES;
    self.guestCloseButton.accessibilityLabel = MOSAICL(@"guest.console.close_guest_application");
    [self.guestCloseButton addTarget:self action:@selector(closeTapped)
                    forControlEvents:UIControlEventPrimaryActionTriggered];
    self.guestCloseButton.hidden = YES;
    [self.guestSurfaceView addSubview:self.guestCloseButton];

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
        [self.guestMetalView.topAnchor constraintEqualToAnchor:self.guestCanvasView.topAnchor],
        [self.guestMetalView.leadingAnchor constraintEqualToAnchor:self.guestCanvasView.leadingAnchor],
        [self.guestMetalView.trailingAnchor constraintEqualToAnchor:self.guestCanvasView.trailingAnchor],
        [self.guestMetalView.bottomAnchor constraintEqualToAnchor:self.guestCanvasView.bottomAnchor],
        [self.guestImageView.topAnchor constraintEqualToAnchor:self.guestCanvasView.topAnchor],
        [self.guestImageView.leadingAnchor constraintEqualToAnchor:self.guestCanvasView.leadingAnchor],
        [self.guestImageView.trailingAnchor constraintEqualToAnchor:self.guestCanvasView.trailingAnchor],
        [self.guestImageView.bottomAnchor constraintEqualToAnchor:self.guestCanvasView.bottomAnchor],
        [self.guestCloseButton.topAnchor constraintEqualToAnchor:self.guestSurfaceView.safeAreaLayoutGuide.topAnchor constant:10.0],
        [self.guestCloseButton.trailingAnchor constraintEqualToAnchor:self.guestSurfaceView.safeAreaLayoutGuide.trailingAnchor constant:-12.0],
        [self.guestCloseButton.widthAnchor constraintEqualToConstant:44.0],
        [self.guestCloseButton.heightAnchor constraintEqualToConstant:44.0],
        [self.activityView.centerXAnchor constraintEqualToAnchor:self.view.centerXAnchor],
        [self.activityView.centerYAnchor constraintEqualToAnchor:self.view.centerYAnchor],
    ]];
}

- (void)viewDidAppear:(BOOL)animated {
    [super viewDidAppear:animated];
    if (self.launched) return;
    self.launched = YES;
    [self.activityView startAnimating];
    const BOOL mirrorAutomation = MOSAICAutomationMatchesBundleIdentifier(self.bundleIdentifier);
    NSURL* automationLogURL = mirrorAutomation ? MOSAICAutomationGuestLogURL() : nil;
    if (automationLogURL != nil) {
        [NSFileManager.defaultManager removeItemAtURL:automationLogURL error:nil];
        MOSAICAppendAutomationGuestLog([NSString stringWithFormat:
            @"[MosaicAutomation] guest=%@ bundle=%@",
            self.appName ?: @"", self.bundleIdentifier ?: @""]);
    }

    self.logSessionID = [MOSAICLogManager.sharedManager beginSessionForApp:self.appName
                                                                appVersion:self.appVersion
                                                          bundleIdentifier:self.bundleIdentifier];
    NSString* bundlePath = self.bundlePath;
    NSArray<NSString*>* launchArguments = [self.launchArguments copy] ?: @[];
    NSString* logSessionID = self.logSessionID;
    __weak __typeof__(self) weakSelf = self;
    MOSAICGuestTerminationHandler runnerTerminationHandler = ^(MOSAICGuestLaunchResult* terminal) {
        MOSAICLogManager* logManager = MOSAICLogManager.sharedManager;
        [logManager endSession:logSessionID outcome:terminal.title];
        NSString* footer = terminal.message.length > 0
            ? [NSString stringWithFormat:@"\n——— %@ (%.2fs) ———\n%@\n", terminal.title, terminal.duration, terminal.message]
            : [NSString stringWithFormat:@"\n——— %@ (%.2fs) ———\n", terminal.title, terminal.duration];
        [logManager appendLine:footer toSession:logSessionID];
        if (mirrorAutomation) MOSAICAppendAutomationGuestLog(footer);
        dispatch_async(dispatch_get_main_queue(), ^{
            __strong __typeof__(weakSelf) strongSelf = weakSelf;
            if (strongSelf == nil) return;
            [strongSelf appendLine:footer];
            if (strongSelf.terminationHandler != nil) {
                strongSelf.terminationHandler(terminal);
            }
        });
    };
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        MOSAICGuestLaunchResult* result = MOSAICLaunchGuest(bundlePath, launchArguments, ^(NSString* line) {
            if (mirrorAutomation) MOSAICAppendAutomationGuestLog(line);
            __strong __typeof__(self) strongSelf = weakSelf;
            if (strongSelf != nil) [strongSelf handleRunnerOutput:line logSessionID:logSessionID];
            else [MOSAICLogManager.sharedManager appendLine:line toSession:logSessionID];
        }, runnerTerminationHandler);
        dispatch_async(dispatch_get_main_queue(), ^{
            NSString* footer = result.message.length > 0
                ? [NSString stringWithFormat:@"\n——— %@ (%.2fs) ———\n%@\n", result.title, result.duration, result.message]
                : [NSString stringWithFormat:@"\n——— %@ (%.2fs) ———\n", result.title, result.duration];
            if (!result.remainsRunning) {
                [MOSAICLogManager.sharedManager endSession:logSessionID outcome:result.title];
                [MOSAICLogManager.sharedManager appendLine:footer toSession:logSessionID];
                if (mirrorAutomation) MOSAICAppendAutomationGuestLog(footer);
            } else {
                NSString* activeMarker =
                    @"[MosaicRunner] sessione mantenuta attiva; il risultato finale verrà registrato alla terminazione del guest.";
                [MOSAICLogManager.sharedManager appendLine:activeMarker toSession:logSessionID];
                if (mirrorAutomation) MOSAICAppendAutomationGuestLog(activeMarker);
            }
            __strong __typeof__(self) strongSelf = weakSelf;
            if (strongSelf == nil) return;
            if (result.inputKey.length > 0) strongSelf.guestInputKey = result.inputKey;
            [strongSelf.activityView stopAnimating];
            [strongSelf appendLine:footer];
            if (strongSelf.completionHandler != nil) strongSelf.completionHandler(result);
        });
    });
}

- (void)handleRunnerOutput:(NSString*)output logSessionID:(NSString*)logSessionID {
    NSArray<NSString*>* lines = [output componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet];
    for (NSString* line in lines) {
        if (line.length == 0) continue;
        static NSString* const marker = @"__MOSAIC_UI__";
        static NSString* const frameMarker = @"__MOSAIC_FRAME__";
        static NSString* const metalMarker = @"__MOSAIC_METAL_SURFACE__";
        if ([line hasPrefix:frameMarker]) {
            NSString* framePath = [line substringFromIndex:frameMarker.length];
            [MOSAICLogManager.sharedManager appendLine:
                [NSString stringWithFormat:@"[MosaicHost] guest frame ricevuto: %@", framePath]
                toSession:logSessionID];
            [self presentGuestFrameAtPath:framePath];
            continue;
        }
        if ([line hasPrefix:metalMarker]) {
            NSArray<NSString*>* fields = [[line substringFromIndex:metalMarker.length] componentsSeparatedByString:@","];
            if (fields.count >= 4) {
                uint32_t surfaceID = (uint32_t)strtoul(fields[0].UTF8String, NULL, 10);
                NSUInteger width = (NSUInteger)strtoull(fields[1].UTF8String, NULL, 10);
                NSUInteger height = (NSUInteger)strtoull(fields[2].UTF8String, NULL, 10);
                NSString* inputKey = fields[3];
                [MOSAICLogManager.sharedManager appendLine:
                    [NSString stringWithFormat:@"[MosaicHost] guest Metal surface ricevuta: %u (%lux%lu)",
                     surfaceID, (unsigned long)width, (unsigned long)height]
                    toSession:logSessionID];
                [self presentGuestMetalSurfaceWithID:surfaceID width:width height:height inputKey:inputKey];
            }
            continue;
        }
        if ([line hasPrefix:marker]) {
            NSData* data = [[line substringFromIndex:marker.length] dataUsingEncoding:NSUTF8StringEncoding];
            NSDictionary* state = data != nil ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
            if ([state isKindOfClass:NSDictionary.class]) {
                [self enqueueGuestState:state];
            }
            continue;
        }
        [MOSAICLogManager.sharedManager appendLine:line toSession:logSessionID];
        dispatch_async(dispatch_get_main_queue(), ^{ [self appendLine:line]; });
    }
}

- (void)presentGuestState:(NSDictionary*)state {
    if (![state[@"visible"] boolValue]) return;
    self.consoleView.hidden = YES;
    self.guestSurfaceView.hidden = NO;
    [self.navigationController setNavigationBarHidden:YES animated:NO];
    self.guestCloseButton.hidden = NO;
    [self.activityView stopAnimating];
    self.guestMetalView.hidden = YES;
    [self.guestMetalView clearSurface];
    self.guestImageView.image = nil;
    self.guestImageView.hidden = YES;

    for (UIView* view in self.guestCanvasView.subviews) {
        if (view == self.guestImageView || view == self.guestMetalView) continue;
        if ([view isKindOfClass:MosaicMetalSurfaceView.class]) continue;
        [view removeFromSuperview];
    }
    const CGFloat guestWidth = MAX(1.0, [state[@"width"] doubleValue]);
    const CGFloat guestHeight = MAX(1.0, [state[@"height"] doubleValue]);
    NSArray* views = [state[@"views"] isKindOfClass:NSArray.class] ? state[@"views"] : @[];
    for (NSDictionary* description in views) {
        if (![description isKindOfClass:NSDictionary.class]) continue;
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
            UIButtonConfiguration* configuration = [UIButtonConfiguration filledButtonConfiguration];
            configuration.title = description[@"text"] ?: MOSAICL(@"ui.guest_console.action");
            configuration.cornerStyle = UIButtonConfigurationCornerStyleMedium;
            button.configuration = configuration;
            [button addTarget:self action:@selector(guestButtonTapped:)
             forControlEvents:UIControlEventPrimaryActionTriggered];
            nativeView = button;
        }
        if (nativeView == nil) continue;
        nativeView.translatesAutoresizingMaskIntoConstraints = NO;
        [self.guestCanvasView addSubview:nativeView];
        const CGFloat x = [description[@"x"] doubleValue] / guestWidth;
        const CGFloat width = [description[@"width"] doubleValue] / guestWidth;
        const CGFloat height = [description[@"height"] doubleValue] / guestHeight;
        const CGFloat top = (guestHeight - [description[@"y"] doubleValue] -
                             [description[@"height"] doubleValue]) / guestHeight;
        [NSLayoutConstraint activateConstraints:@[
            [NSLayoutConstraint constraintWithItem:nativeView attribute:NSLayoutAttributeLeading
                                         relatedBy:NSLayoutRelationEqual toItem:self.guestCanvasView
                                         attribute:NSLayoutAttributeWidth multiplier:x constant:0],
            [NSLayoutConstraint constraintWithItem:nativeView attribute:NSLayoutAttributeTop
                                         relatedBy:NSLayoutRelationEqual toItem:self.guestCanvasView
                                         attribute:NSLayoutAttributeHeight multiplier:top constant:0],
            [nativeView.widthAnchor constraintEqualToAnchor:self.guestCanvasView.widthAnchor multiplier:MAX(0.01, width)],
            [nativeView.heightAnchor constraintEqualToAnchor:self.guestCanvasView.heightAnchor multiplier:MAX(0.01, height)],
        ]];
    }
}

- (void)enqueueGuestState:(NSDictionary*)state {
    if (![state isKindOfClass:NSDictionary.class] || ![state[@"visible"] boolValue]) return;

    BOOL schedule = NO;
    CFTimeInterval delay = 0.0;
    @synchronized (self) {
        self.pendingGuestState = [state copy];
        if (!self.guestStatePresentationScheduled) {
            self.guestStatePresentationScheduled = YES;
            schedule = YES;
            delay = MAX(0.0, self.guestStateNextPresentationTime - CACurrentMediaTime());
        }
    }
    if (!schedule) return;

    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                  (int64_t)(delay * (NSTimeInterval)NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        [self flushPendingGuestState];
    });
}

- (void)flushPendingGuestState {
    NSAssert(NSThread.isMainThread, @"Guest state flush must run on the main thread");
    NSDictionary* state = nil;
    @synchronized (self) {
        state = [self.pendingGuestState copy];
        self.pendingGuestState = nil;
    }
    if (state != nil) {
        [self presentGuestState:state];
        self.guestStateNextPresentationTime = CACurrentMediaTime() + (1.0 / 30.0);
    }

    BOOL schedule = NO;
    CFTimeInterval delay = 0.0;
    @synchronized (self) {
        if (self.pendingGuestState != nil) {
            schedule = YES;
            delay = MAX(0.0, self.guestStateNextPresentationTime - CACurrentMediaTime());
        } else {
            self.guestStatePresentationScheduled = NO;
        }
    }
    if (schedule) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                      (int64_t)(delay * (NSTimeInterval)NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
            [self flushPendingGuestState];
        });
    }
}

- (void)presentGuestMetalSurfaceWithID:(uint32_t)surfaceID
                                 width:(NSUInteger)width
                                height:(NSUInteger)height
                              inputKey:(NSString*)inputKey {
    if (surfaceID == 0 || width == 0 || height == 0) return;

    BOOL schedule = NO;
    CFTimeInterval delay = 0.0;
    @synchronized (self) {
        self.pendingMetalSurfaceID = surfaceID;
        self.pendingMetalSurfaceWidth = width;
        self.pendingMetalSurfaceHeight = height;
        if (inputKey.length > 0) self.pendingMetalInputKey = inputKey;
        if (!self.metalSurfacePresentationScheduled) {
            self.metalSurfacePresentationScheduled = YES;
            schedule = YES;
            delay = MAX(0.0, self.metalSurfaceNextPresentationTime -
                        CACurrentMediaTime());
        }
    }
    if (!schedule) return;

    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                  (int64_t)(delay * (NSTimeInterval)NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        [self flushPendingMetalSurface];
    });
}

- (void)flushPendingMetalSurface {
    NSAssert(NSThread.isMainThread, @"Metal surface flush must run on the main thread");

    uint32_t surfaceID = 0;
    NSUInteger width = 0;
    NSUInteger height = 0;
    NSString* inputKey = nil;
    @synchronized (self) {
        surfaceID = self.pendingMetalSurfaceID;
        width = self.pendingMetalSurfaceWidth;
        height = self.pendingMetalSurfaceHeight;
        inputKey = [self.pendingMetalInputKey copy];
        self.pendingMetalSurfaceID = 0;
        self.pendingMetalSurfaceWidth = 0;
        self.pendingMetalSurfaceHeight = 0;
        self.pendingMetalInputKey = nil;
    }

    if (surfaceID != 0 && width > 0 && height > 0) {
        self.consoleView.hidden = YES;
        self.guestSurfaceView.hidden = NO;
        [self.navigationController setNavigationBarHidden:YES animated:NO];
        self.guestCloseButton.hidden = NO;
        self.guestLogicalSize = CGSizeMake(width, height);
        if (inputKey.length > 0) self.guestInputKey = inputKey;
        self.guestImageView.image = nil;
        self.guestImageView.hidden = NO;
        self.guestMetalView.hidden = NO;
        [self.guestMetalView presentIOSurfaceWithID:surfaceID width:width height:height];
        if (!self.guestImageView.isFirstResponder) [self.guestImageView becomeFirstResponder];
        [self.activityView stopAnimating];
        // Keep the host renderer bounded even if FreeCAD emits faster than the
        // display can present.  The next flush will use the newest pending ID.
        self.metalSurfaceNextPresentationTime = CACurrentMediaTime() + (1.0 / 30.0);
    }

    BOOL schedule = NO;
    CFTimeInterval delay = 0.0;
    @synchronized (self) {
        if (self.pendingMetalSurfaceID != 0) {
            schedule = YES;
            delay = MAX(0.0, self.metalSurfaceNextPresentationTime -
                        CACurrentMediaTime());
        } else {
            self.metalSurfacePresentationScheduled = NO;
        }
    }
    if (schedule) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                      (int64_t)(delay * (NSTimeInterval)NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
            [self flushPendingMetalSurface];
        });
    }
}

- (void)presentGuestFrameAtPath:(NSString*)path {
    if (path.length == 0) return;
    NSData* data = [NSData dataWithContentsOfFile:path];
    UIImage* image = data.length > 0 ? [UIImage imageWithData:data scale:1.0] : nil;
    if (image == nil) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        self.consoleView.hidden = YES;
        self.guestSurfaceView.hidden = NO;
        [self.navigationController setNavigationBarHidden:YES animated:NO];
        self.guestCloseButton.hidden = NO;
        self.guestMetalView.hidden = YES;
        [self.guestMetalView clearSurface];
        UIImage* presented = image;
        if (self.guestLogicalSize.width >= 1.0 &&
            image.size.width >= self.guestLogicalSize.width * 1.5) {
            presented = [UIImage imageWithCGImage:image.CGImage
                                            scale:image.size.width / self.guestLogicalSize.width
                                      orientation:UIImageOrientationUp];
        } else if (self.guestLogicalSize.width < 1.0 || self.guestLogicalSize.height < 1.0) {
            self.guestLogicalSize = CGSizeMake(MAX(1.0, image.size.width),
                                               MAX(1.0, image.size.height));
        }
        self.guestImageView.image = presented;
        self.guestImageView.hidden = NO;
        NSString* inputKey = path.lastPathComponent.stringByDeletingPathExtension;
        if (inputKey.length > 0) self.guestInputKey = inputKey;
        if (!self.guestImageView.isFirstResponder) [self.guestImageView becomeFirstResponder];
        [self.activityView stopAnimating];
    });
}

- (BOOL)convertGuestPoint:(CGPoint)point clampOutside:(BOOL)clampOutside
                toLogical:(CGPoint*)logical {
    if (logical == NULL) return NO;
    const CGSize viewSize = self.guestImageView.bounds.size;
    const CGSize logicalSize = self.guestLogicalSize.width >= 1.0 && self.guestLogicalSize.height >= 1.0
        ? self.guestLogicalSize
        : self.guestImageView.image.size;
    if (viewSize.width < 1.0 || viewSize.height < 1.0 ||
        logicalSize.width < 1.0 || logicalSize.height < 1.0) {
        return NO;
    }

    // Qt WindowServer presents the guest screen scale-to-fill. Map finger
    // taps the same way; aspect-fit of a nil UIImage would miss the widgets
    // that are actually on screen.
    if (self.guestImageView.image == nil) {
        CGPoint mapped = CGPointMake(point.x / viewSize.width * logicalSize.width,
                                     point.y / viewSize.height * logicalSize.height);
        const CGRect screen = CGRectMake(0.0, 0.0, logicalSize.width, logicalSize.height);
        if (!CGRectContainsPoint(CGRectInset(screen, -1.0, -1.0), mapped)) {
            if (!clampOutside) return NO;
            mapped.x = MIN(MAX(mapped.x, 0.0), logicalSize.width);
            mapped.y = MIN(MAX(mapped.y, 0.0), logicalSize.height);
        }
        logical->x = mapped.x;
        logical->y = mapped.y;
        return YES;
    }

    mosaic::runtime::InputPoint mapped{};
    const bool ok = mosaic::runtime::mapHostPointToGuest(
        {(double)point.x, (double)point.y},
        {(double)viewSize.width, (double)viewSize.height},
        {(double)self.guestImageView.image.size.width,
         (double)self.guestImageView.image.size.height},
        {(double)logicalSize.width, (double)logicalSize.height},
        clampOutside,
        mapped);
    if (!ok) return NO;
    logical->x = (CGFloat)mapped.x;
    logical->y = (CGFloat)mapped.y;
    return YES;
}

- (void)sendGuestMouseEvent:(MOSAICGuestInputKind)kind point:(CGPoint)point
                    buttons:(NSUInteger)buttons button:(NSInteger)button {
    if (self.guestInputKey.length == 0) return;
    const BOOL isDown = kind == MOSAICGuestInputKindMouseDown;
    const BOOL isUp = kind == MOSAICGuestInputKindMouseUp;
    const BOOL isMove = kind == MOSAICGuestInputKindMouseMove;
    if (!isDown && !isUp && !isMove) return;

    if (isUp && !self.guestPointerSequenceActive) return;
    if (isMove && buttons != 0 && !self.guestPointerSequenceActive) return;
    const BOOL clampOutside = isUp || (isMove && buttons != 0 && self.guestPointerSequenceActive) ||
                              (isDown && self.guestPointerSequenceActive);

    CGPoint logical = CGPointZero;
    if (![self convertGuestPoint:point clampOutside:clampOutside toLogical:&logical]) return;
    if (isDown) self.guestPointerSequenceActive = YES;

    MOSAICGuestInputEvent event = {};
    event.kind = kind;
    event.x = logical.x;
    event.y = logical.y;
    event.buttons = (uint32_t)buttons;
    event.button = (int32_t)button;
    (void)MOSAICSendGuestTypedInputEvent(self.guestInputKey, &event, nil);
    if (isUp && buttons == 0) self.guestPointerSequenceActive = NO;
}

- (void)sendGuestScrollEventAtPoint:(CGPoint)point deltaX:(CGFloat)deltaX
                             deltaY:(CGFloat)deltaY {
    if (self.guestInputKey.length == 0) return;
    CGPoint logical = CGPointZero;
    // Scrolling is a continuous gesture. Clamp it to the closest content edge
    // so a small excursion into a letterbox strip does not abruptly stop it.
    if (![self convertGuestPoint:point clampOutside:YES toLogical:&logical]) return;
    MOSAICGuestInputEvent event = {};
    event.kind = MOSAICGuestInputKindScroll;
    event.x = logical.x;
    event.y = logical.y;
    event.deltaX = deltaX;
    event.deltaY = deltaY;
    (void)MOSAICSendGuestTypedInputEvent(self.guestInputKey, &event, nil);
}

- (void)sendGuestKeyEvent:(MOSAICGuestInputKind)kind keyCode:(NSUInteger)keyCode
               characters:(NSString*)characters modifiers:(NSUInteger)modifiers
                 isRepeat:(BOOL)isRepeat {
    if (self.guestInputKey.length == 0) return;
    if (kind != MOSAICGuestInputKindKeyDown &&
        kind != MOSAICGuestInputKindKeyUp &&
        kind != MOSAICGuestInputKindFlagsChanged) return;
    MOSAICGuestInputEvent event = {};
    event.kind = kind;
    event.keyCode = (uint32_t)keyCode;
    event.modifiers = (uint32_t)modifiers;
    event.isRepeat = isRepeat ? 1u : 0u;
    (void)MOSAICSendGuestTypedInputEvent(self.guestInputKey, &event, characters ?: @"");
}

- (void)guestButtonTapped:(UIButton*)sender {
    UIImpactFeedbackGenerator* feedback = [[UIImpactFeedbackGenerator alloc]
        initWithStyle:UIImpactFeedbackStyleLight];
    [feedback impactOccurred];
}

- (void)appendLine:(NSString*)line {
    if (line.length == 0) return;
    NSString* updated = [self.consoleView.text stringByAppendingFormat:@"%@\n", line];
    static const NSUInteger maxConsoleCharacters = 120000;
    if (updated.length > maxConsoleCharacters) {
        updated = [updated substringFromIndex:updated.length - maxConsoleCharacters];
    }
    self.consoleView.text = updated;
    [self.consoleView scrollRangeToVisible:NSMakeRange(self.consoleView.text.length, 0)];
}

- (void)closeTapped { [self dismissViewControllerAnimated:YES completion:nil]; }

- (void)viewWillDisappear:(BOOL)animated {
    [super viewWillDisappear:animated];
    self.guestPointerSequenceActive = NO;
    [self.navigationController setNavigationBarHidden:NO animated:NO];
}

@end

NS_ASSUME_NONNULL_END
