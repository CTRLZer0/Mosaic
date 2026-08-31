/*
 * Mosaic — guest live-console backpressure.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: batches verbose guest stdout/stderr before it reaches UIKit and
 *         appends incrementally to TextKit instead of rebuilding UITextView
 *         contents for every line.
 * Changelog:
 * - 2026-08-31: route hosted WebKit records through the existing PR19 presentation parser.
 * - 2026-08-30: copy only minimal frame/UI markers into the HUD side-buffer.
 * - 2026-08-30: preserve Qt window identity for per-window-safe HUD frame accounting.
 * - 2026-08-30: batch HUD telemetry on the existing parser to avoid per-frame main-thread dispatches.
 * - 2026-08-30: attach the performance HUD to the existing PR19 presentation/output pass.
 * - 2026-08-30: route native Qt window surfaces to the per-window compositor.
 * - 2026-08-29: initial implementation with bounded backlog and 30 Hz UI flush.
 */
#import "MosaicGuestConsoleController.h"

#import "MosaicDiagnosticsManager.h"
#import "MosaicLogManager.h"
#import "MosaicPerformanceHUD.h"
#import "MosaicGuestConsoleController+HostedWebView.inc"

#import <objc/runtime.h>
#include <stdlib.h>

NS_ASSUME_NONNULL_BEGIN

static const NSTimeInterval kMosaicLiveConsoleFlushInterval = 1.0 / 30.0;
static const NSUInteger kMosaicLiveConsoleMaximumPendingCharacters = 512 * 1024;
static const NSUInteger kMosaicLiveConsoleRetainedPendingCharacters = 256 * 1024;
static const NSUInteger kMosaicLiveConsoleTextHighWaterCharacters = 160000;
static const NSUInteger kMosaicLiveConsoleTextTargetCharacters = 120000;
static const void* kMosaicLiveConsoleAccumulatorKey = &kMosaicLiveConsoleAccumulatorKey;
static const void* kMosaicPerformanceHUDKey = &kMosaicPerformanceHUDKey;

@interface MOSAICLiveConsoleAccumulator : NSObject
@property(nonatomic, strong) NSLock* lock;
@property(nonatomic, strong) NSMutableString* pendingText;
@property(nonatomic, assign) BOOL flushScheduled;
@property(nonatomic, assign) BOOL backlogTrimmed;
@end

@implementation MOSAICLiveConsoleAccumulator

- (instancetype)init {
    self = [super init];
    if (self) {
        _lock = [[NSLock alloc] init];
        _pendingText = [NSMutableString string];
    }
    return self;
}

- (BOOL)enqueueText:(NSString*)text {
    if (text.length == 0) return NO;
    [self.lock lock];
    [self.pendingText appendString:text];
    if (![self.pendingText hasSuffix:@"\n"]) [self.pendingText appendString:@"\n"];

    if (self.pendingText.length > kMosaicLiveConsoleMaximumPendingCharacters) {
        NSUInteger desiredStart = self.pendingText.length > kMosaicLiveConsoleRetainedPendingCharacters
            ? self.pendingText.length - kMosaicLiveConsoleRetainedPendingCharacters : 0;
        NSString* snapshot = [self.pendingText copy];
        NSRange searchRange = NSMakeRange(desiredStart, snapshot.length - desiredStart);
        NSRange newline = [snapshot rangeOfString:@"\n" options:0 range:searchRange];
        NSUInteger deleteLength = newline.location != NSNotFound
            ? NSMaxRange(newline) : desiredStart;
        if (deleteLength > 0 && deleteLength <= self.pendingText.length) {
            [self.pendingText deleteCharactersInRange:NSMakeRange(0, deleteLength)];
            self.backlogTrimmed = YES;
        }
    }

    BOOL shouldSchedule = !self.flushScheduled;
    if (shouldSchedule) self.flushScheduled = YES;
    [self.lock unlock];
    return shouldSchedule;
}

- (NSString*)drainBacklogTrimmed:(BOOL*)backlogTrimmed {
    [self.lock lock];
    NSString* drained = [self.pendingText copy];
    [self.pendingText setString:@""];
    BOOL trimmed = self.backlogTrimmed;
    self.backlogTrimmed = NO;
    self.flushScheduled = NO;
    [self.lock unlock];
    if (backlogTrimmed != NULL) *backlogTrimmed = trimmed;
    return drained;
}

@end

@interface MosaicGuestConsoleController (LiveConsolePrivate)
@property(nonatomic, copy) NSString* appName;
@property(nonatomic, strong) UITextView* consoleView;
- (void)handleRunnerOutput:(NSString*)output logSessionID:(NSString*)logSessionID;
- (void)appendLine:(NSString*)line;
- (void)presentGuestState:(NSDictionary*)state;
- (void)enqueueGuestState:(NSDictionary*)state;
- (void)presentGuestFrameAtPath:(NSString*)path;
- (void)presentGuestMetalSurfaceWithID:(uint32_t)surfaceID
                                 width:(NSUInteger)width
                                height:(NSUInteger)height
                              inputKey:(NSString*)inputKey;
- (void)mosaic_presentQtWindowSurfaceWithID:(uint32_t)surfaceID
                                      width:(NSUInteger)surfaceWidth
                                     height:(NSUInteger)surfaceHeight
                                   inputKey:(NSString*)inputKey
                                   windowID:(uint64_t)windowID
                                          x:(NSInteger)x
                                          y:(NSInteger)y
                                      width:(NSInteger)windowWidth
                                     height:(NSInteger)windowHeight
                                     zOrder:(NSInteger)zOrder
                                    visible:(BOOL)visible
                                      alive:(BOOL)alive
                                screenWidth:(NSInteger)screenWidth
                               screenHeight:(NSInteger)screenHeight;
@end

@interface MosaicGuestConsoleController (LiveConsole)
- (void)mosaic_liveViewDidLoad;
- (void)mosaic_liveHandleRunnerOutput:(NSString*)output logSessionID:(NSString*)logSessionID;
- (void)mosaic_liveAppendLine:(NSString*)line;
- (void)mosaic_enqueueLiveConsoleText:(NSString*)text;
- (void)mosaic_flushLiveConsole;
- (nullable MosaicPerformanceHUDView*)mosaic_performanceHUD;
- (void)mosaic_installPerformanceHUD;
@end

@implementation MosaicGuestConsoleController (LiveConsole)

+ (void)load {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSArray<NSArray<NSString*>*>* pairs = @[
            @[ NSStringFromSelector(@selector(viewDidLoad)),
               NSStringFromSelector(@selector(mosaic_liveViewDidLoad)) ],
            @[ NSStringFromSelector(@selector(handleRunnerOutput:logSessionID:)),
               NSStringFromSelector(@selector(mosaic_liveHandleRunnerOutput:logSessionID:)) ],
            @[ NSStringFromSelector(@selector(appendLine:)),
               NSStringFromSelector(@selector(mosaic_liveAppendLine:)) ],
        ];
        for (NSArray<NSString*>* pair in pairs) {
            Method original = class_getInstanceMethod(self, NSSelectorFromString(pair[0]));
            Method replacement = class_getInstanceMethod(self, NSSelectorFromString(pair[1]));
            if (original != NULL && replacement != NULL) {
                method_exchangeImplementations(original, replacement);
            }
        }
    });
}

- (MOSAICLiveConsoleAccumulator*)mosaic_liveConsoleAccumulator {
    MOSAICLiveConsoleAccumulator* accumulator = objc_getAssociatedObject(
        self, kMosaicLiveConsoleAccumulatorKey);
    if (accumulator != nil) return accumulator;
    @synchronized (self) {
        accumulator = objc_getAssociatedObject(self, kMosaicLiveConsoleAccumulatorKey);
        if (accumulator == nil) {
            accumulator = [[MOSAICLiveConsoleAccumulator alloc] init];
            objc_setAssociatedObject(self, kMosaicLiveConsoleAccumulatorKey,
                                     accumulator, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        }
    }
    return accumulator;
}

- (nullable MosaicPerformanceHUDView*)mosaic_performanceHUD {
    return objc_getAssociatedObject(self, kMosaicPerformanceHUDKey);
}

- (void)mosaic_installPerformanceHUD {
    if ([self mosaic_performanceHUD] != nil) return;

    MosaicPerformanceHUDView* hud = [[MosaicPerformanceHUDView alloc]
        initWithAppName:self.appName.length > 0 ? self.appName : @"Guest"
            previewMode:NO];
    [self.view addSubview:hud];
    [NSLayoutConstraint activateConstraints:@[
        [hud.leadingAnchor constraintEqualToAnchor:self.view.leadingAnchor],
        [hud.trailingAnchor constraintEqualToAnchor:self.view.trailingAnchor],
        [hud.topAnchor constraintEqualToAnchor:self.view.topAnchor],
        [hud.bottomAnchor constraintEqualToAnchor:self.view.bottomAnchor],
    ]];
    objc_setAssociatedObject(self, kMosaicPerformanceHUDKey,
                             hud, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (void)mosaic_liveViewDidLoad {
    [self mosaic_liveViewDidLoad];
    // TextKit otherwise tends to lay out the entire retained console after
    // edits. The live view only needs the currently visible portion.
    self.consoleView.layoutManager.allowsNonContiguousLayout = YES;

    // PR #19 already owns the one authoritative guest presentation swizzle.
    // Install the HUD here rather than adding another swizzle or touching the
    // Cocoa/Metal/Qt framebuffer/compositor path.
    [self mosaic_installPerformanceHUD];
}

- (void)mosaic_enqueueLiveConsoleText:(NSString*)text {
    if (text.length == 0) return;
    MOSAICLiveConsoleAccumulator* accumulator = [self mosaic_liveConsoleAccumulator];
    if (![accumulator enqueueText:text]) return;

    __weak __typeof__(self) weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(kMosaicLiveConsoleFlushInterval * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) [self mosaic_flushLiveConsole];
    });
}

- (void)mosaic_flushLiveConsole {
    NSAssert(NSThread.isMainThread, @"Live console flush must run on the main thread");
    BOOL backlogTrimmed = NO;
    NSString* text = [[self mosaic_liveConsoleAccumulator] drainBacklogTrimmed:&backlogTrimmed];
    if (text.length == 0) return;

    // Once a graphical guest surface is active there is no reason to spend
    // TextKit/layout time maintaining a hidden console. The complete output is
    // still persisted by MOSAICLogManager.
    if (self.consoleView == nil || self.consoleView.hidden) return;

    if (backlogTrimmed) {
        NSString* appName = self.appName.length > 0 ? self.appName : @"Guest";
        [MOSAICDiagnosticsManager.sharedManager recordBreadcrumb:
            [NSString stringWithFormat:@"Live console backlog ridotto: %@", appName]];
        text = [NSString stringWithFormat:
            @"[Mosaic] Output live ridotto per proteggere la UI; il log persistito della run resta completo.\n%@",
            text];
    }
    [self appendLine:text];
}

- (void)mosaic_liveHandleRunnerOutput:(NSString*)output logSessionID:(NSString*)logSessionID {
    if (output.length == 0 || logSessionID.length == 0) return;

    static NSString* const marker = @"__MOSAIC_UI__";
    static NSString* const frameMarker = @"__MOSAIC_FRAME__";
    static NSString* const qtWindowMarker = @"__MOSAIC_QT_WINDOW_SURFACE__";
    static NSString* const metalMarker = @"__MOSAIC_METAL_SURFACE__";
    static NSString* const webViewMarker = @"__MOSAIC_WEBVIEW__";
    MOSAICLogManager* logManager = MOSAICLogManager.sharedManager;
    MosaicPerformanceHUDView* performanceHUD = [self mosaic_performanceHUD];
    BOOL hudEnabled = performanceHUD != nil &&
        [NSUserDefaults.standardUserDefaults boolForKey:MOSAICPerformanceHUDEnabledKey];
    NSMutableString* hudTelemetry = hudEnabled ? [NSMutableString string] : nil;
    NSMutableString* ordinary = [NSMutableString string];

    void (^flushOrdinary)(void) = ^{
        if (ordinary.length == 0) return;
        NSString* batch = [ordinary copy];
        [ordinary setString:@""];
        [logManager appendLine:batch toSession:logSessionID];
        [self mosaic_enqueueLiveConsoleText:batch];
    };

    void (^appendHUDLine)(NSString*) = ^(NSString* line) {
        if (hudTelemetry == nil || line.length == 0) return;
        if (hudTelemetry.length > 0) [hudTelemetry appendString:@"\n"];
        [hudTelemetry appendString:line];
    };

    NSArray<NSString*>* lines = [output componentsSeparatedByCharactersInSet:
        NSCharacterSet.newlineCharacterSet];
    for (NSString* line in lines) {
        if (line.length == 0) continue;

        // Reuse PR #19's existing line parser and copy only what each metric
        // needs. Large UI JSON/frame paths never get duplicated into the HUD.
        if ([line hasPrefix:frameMarker]) appendHUDLine(frameMarker);
        else if ([line hasPrefix:metalMarker]) appendHUDLine(metalMarker);
        else if ([line hasPrefix:qtWindowMarker]) appendHUDLine(line);
        else if ([line hasPrefix:marker]) appendHUDLine(marker);
        else if ([line hasPrefix:@"[MosaicRunner] heartbeat"] ||
                 [line hasPrefix:@"[MosaicRunner] slot="]) appendHUDLine(line);

        if ([line hasPrefix:webViewMarker]) {
            flushOrdinary();
            NSData* data = [[line substringFromIndex:webViewMarker.length]
                dataUsingEncoding:NSUTF8StringEncoding];
            NSDictionary* record = data != nil
                ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
            if ([record isKindOfClass:NSDictionary.class]) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    [self mosaic_handleHostedWebViewRecord:record];
                });
            }
            continue;
        }

        if ([line hasPrefix:frameMarker]) {
            flushOrdinary();
            NSString* framePath = [line substringFromIndex:frameMarker.length];
            [logManager appendLine:
                [NSString stringWithFormat:@"[MosaicHost] guest frame ricevuto: %@", framePath]
                          toSession:logSessionID];
            [self presentGuestFrameAtPath:framePath];
            continue;
        }

        if ([line hasPrefix:qtWindowMarker]) {
            flushOrdinary();
            NSArray<NSString*>* fields = [[line substringFromIndex:qtWindowMarker.length]
                componentsSeparatedByString:@","];
            if (fields.count >= 14) {
                uint32_t surfaceID = (uint32_t)strtoul(fields[0].UTF8String, NULL, 10);
                NSUInteger surfaceWidth = (NSUInteger)strtoull(fields[1].UTF8String, NULL, 10);
                NSUInteger surfaceHeight = (NSUInteger)strtoull(fields[2].UTF8String, NULL, 10);
                NSString* inputKey = fields[3];
                uint64_t windowID = strtoull(fields[4].UTF8String, NULL, 10);
                NSInteger x = (NSInteger)strtoll(fields[5].UTF8String, NULL, 10);
                NSInteger y = (NSInteger)strtoll(fields[6].UTF8String, NULL, 10);
                NSInteger windowWidth = (NSInteger)strtoll(fields[7].UTF8String, NULL, 10);
                NSInteger windowHeight = (NSInteger)strtoll(fields[8].UTF8String, NULL, 10);
                NSInteger zOrder = (NSInteger)strtoll(fields[9].UTF8String, NULL, 10);
                BOOL visible = strtol(fields[10].UTF8String, NULL, 10) != 0;
                BOOL alive = strtol(fields[11].UTF8String, NULL, 10) != 0;
                NSInteger screenWidth = (NSInteger)strtoll(fields[12].UTF8String, NULL, 10);
                NSInteger screenHeight = (NSInteger)strtoll(fields[13].UTF8String, NULL, 10);
                [logManager appendLine:
                    [NSString stringWithFormat:
                        @"[MosaicHost] Qt window=%llu surface=%u frame=%ld,%ld %ldx%ld z=%ld visible=%d alive=%d",
                        (unsigned long long)windowID, surfaceID,
                        (long)x, (long)y, (long)windowWidth, (long)windowHeight,
                        (long)zOrder, visible, alive]
                              toSession:logSessionID];
                [self mosaic_presentQtWindowSurfaceWithID:surfaceID
                                                    width:surfaceWidth
                                                   height:surfaceHeight
                                                 inputKey:inputKey
                                                 windowID:windowID
                                                        x:x y:y
                                                    width:windowWidth
                                                   height:windowHeight
                                                   zOrder:zOrder
                                                  visible:visible
                                                    alive:alive
                                              screenWidth:screenWidth
                                             screenHeight:screenHeight];
            }
            continue;
        }

        if ([line hasPrefix:metalMarker]) {
            flushOrdinary();
            NSArray<NSString*>* fields = [[line substringFromIndex:metalMarker.length]
                componentsSeparatedByString:@","];
            if (fields.count >= 4) {
                uint32_t surfaceID = (uint32_t)strtoul(fields[0].UTF8String, NULL, 10);
                NSUInteger width = (NSUInteger)strtoull(fields[1].UTF8String, NULL, 10);
                NSUInteger height = (NSUInteger)strtoull(fields[2].UTF8String, NULL, 10);
                NSString* inputKey = fields[3];
                [logManager appendLine:
                    [NSString stringWithFormat:@"[MosaicHost] guest Metal surface ricevuta: %u (%lux%lu)",
                     surfaceID, (unsigned long)width, (unsigned long)height]
                              toSession:logSessionID];
                [self presentGuestMetalSurfaceWithID:surfaceID
                                               width:width
                                              height:height
                                            inputKey:inputKey];
            }
            continue;
        }

        if ([line hasPrefix:marker]) {
            flushOrdinary();
            NSData* data = [[line substringFromIndex:marker.length]
                dataUsingEncoding:NSUTF8StringEncoding];
            NSDictionary* state = data != nil
                ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
            if ([state isKindOfClass:NSDictionary.class]) {
                [self enqueueGuestState:state];
            }
            continue;
        }

        if (ordinary.length > 0) [ordinary appendString:@"\n"];
        [ordinary appendString:line];
    }

    if (hudTelemetry.length > 0) [performanceHUD noteGuestOutput:hudTelemetry];
    flushOrdinary();
}

- (void)mosaic_liveAppendLine:(NSString*)line {
    if (line.length == 0) return;
    if (!NSThread.isMainThread) {
        [self mosaic_enqueueLiveConsoleText:line];
        return;
    }

    UITextView* textView = self.consoleView;
    if (textView == nil || textView.hidden) return;

    CGFloat visibleBottom = textView.contentOffset.y + CGRectGetHeight(textView.bounds) -
                            textView.adjustedContentInset.bottom;
    BOOL pinnedToBottom = textView.contentSize.height <= CGRectGetHeight(textView.bounds) + 1.0 ||
                          visibleBottom >= textView.contentSize.height - 48.0;

    NSString* addition = [line hasSuffix:@"\n"] ? line : [line stringByAppendingString:@"\n"];
    NSMutableAttributedString* storage = textView.textStorage;
    UIFont* font = textView.font ?: [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular];
    UIColor* color = textView.textColor ?: UIColor.whiteColor;

    [storage beginEditing];
    [storage appendAttributedString:[[NSAttributedString alloc]
        initWithString:addition
            attributes:@{ NSFontAttributeName : font,
                          NSForegroundColorAttributeName : color }]];

    if (storage.length > kMosaicLiveConsoleTextHighWaterCharacters) {
        NSUInteger desiredDrop = storage.length > kMosaicLiveConsoleTextTargetCharacters
            ? storage.length - kMosaicLiveConsoleTextTargetCharacters : 0;
        NSString* plain = storage.string;
        NSUInteger dropLength = desiredDrop;
        if (desiredDrop < plain.length) {
            NSRange searchRange = NSMakeRange(desiredDrop, plain.length - desiredDrop);
            NSRange newline = [plain rangeOfString:@"\n" options:0 range:searchRange];
            if (newline.location != NSNotFound) {
                dropLength = NSMaxRange(newline);
            } else if (desiredDrop < plain.length) {
                dropLength = NSMaxRange([plain rangeOfComposedCharacterSequenceAtIndex:desiredDrop]);
            }
        }
        if (dropLength > 0 && dropLength <= storage.length) {
            [storage deleteCharactersInRange:NSMakeRange(0, dropLength)];
        }
    }
    [storage endEditing];

    // Do not steal the reader's position if they intentionally scrolled up to
    // inspect earlier output. Auto-follow resumes naturally once they return
    // close to the bottom.
    if (pinnedToBottom && textView.window != nil && storage.length > 0) {
        [textView scrollRangeToVisible:NSMakeRange(storage.length - 1, 1)];
    }
}

@end

NS_ASSUME_NONNULL_END