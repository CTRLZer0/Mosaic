/*
 * Mosaic — guest live-console backpressure.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: batches verbose guest stdout/stderr before it reaches UIKit and
 *         publishes bounded snapshots without mutating TextKit during scroll.
 * Changelog:
 * - 2026-08-31: preserve WindowServer surface parsing while routing hosted WebKit records.
 * - 2026-08-30: pause TextKit publication during scroll and bound UI snapshots.
 * - 2026-08-30: copy only minimal frame/UI markers into the HUD side-buffer.
 * - 2026-08-30: preserve Qt window identity for per-window-safe HUD frame accounting.
 * - 2026-08-30: keep crash backtraces and huge guest dumps off TextKit.
 * - 2026-08-30: batch HUD telemetry on the existing parser to avoid per-frame main-thread dispatches.
 * - 2026-08-30: attach the performance HUD to the existing PR19 presentation/output pass.
 * - 2026-08-30: route native Qt window surfaces to the per-window compositor.
 * - 2026-08-29: initial implementation with bounded backlog and 30 Hz UI flush.
 */
#import "MosaicGuestConsoleController.h"

#import "MosaicDiagnosticsManager.h"
#import "MosaicGuestConsoleController+HostedWebView.h"
#import "MosaicLogManager.h"
#import "MosaicPerformanceHUD.h"

#import <objc/runtime.h>
#include <stdlib.h>

NS_ASSUME_NONNULL_BEGIN

static const NSTimeInterval kMosaicLiveConsoleFlushInterval = 1.0 / 15.0;
static const NSTimeInterval kMosaicLiveConsoleScrollRetryInterval = 0.20;
static const NSUInteger kMosaicLiveConsoleMaximumPendingCharacters = 128 * 1024;
static const NSUInteger kMosaicLiveConsoleRetainedPendingCharacters = 64 * 1024;
static const NSUInteger kMosaicLiveConsoleTextMaximumCharacters = 48 * 1024;
static const NSUInteger kMosaicLiveConsoleDisplayChunkMaximumCharacters = 8 * 1024;

static NSString* MOSAICLiveConsoleDisplayText(NSString* text) {
    if (text.length == 0) return text;
    if ([text containsString:@"[MosaicRunner] crash backtrace:"] ||
        [text containsString:@"[MosaicRunner] guest fatal signal:"]) {
        return @"[MosaicRunner] guest fatal signal catturato; backtrace completo nel log persistito.";
    }
    if ([text containsString:@"SDK/AOT: preparato"] && text.length > 400) {
        return @"[Mosaic] Preparazione dipendenze in corso; il dettaglio resta nel log persistito.";
    }
    if (text.length > kMosaicLiveConsoleDisplayChunkMaximumCharacters) {
        return [NSString stringWithFormat:
            @"[Mosaic] Blocco di output (%lu caratteri) ridotto in console; il log persistito resta completo.",
            (unsigned long)text.length];
    }
    return text;
}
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
- (void)mosaic_presentGuestSurfaceAtPath:(NSString*)path;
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
- (void)mosaic_scheduleLiveConsoleRetry;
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
    // Keep TextKit's layout contiguous. Prefix deletion combined with
    // non-contiguous layout can leave stale line fragments while UIScrollView
    // is decelerating (observed as _NSLayoutTreeLineFragment... crashes).
    self.consoleView.layoutManager.allowsNonContiguousLayout = NO;

    // PR #19 already owns the one authoritative guest presentation swizzle.
    // Install the HUD here rather than adding another swizzle or touching the
    // Cocoa/Metal/Qt framebuffer/compositor path.
    [self mosaic_installPerformanceHUD];
}

- (void)mosaic_scheduleLiveConsoleRetry {
    __weak __typeof__(self) weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,
                                 (int64_t)(kMosaicLiveConsoleScrollRetryInterval * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{
        __strong __typeof__(weakSelf) self = weakSelf;
        if (self != nil) [self mosaic_flushLiveConsole];
    });
}

- (void)mosaic_enqueueLiveConsoleText:(NSString*)text {
    text = MOSAICLiveConsoleDisplayText(text);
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

    UITextView* textView = self.consoleView;
    if (textView != nil && !textView.hidden) {
        CGFloat visibleBottom = textView.contentOffset.y + CGRectGetHeight(textView.bounds) -
                                textView.adjustedContentInset.bottom;
        BOOL pinnedToBottom = textView.contentSize.height <= CGRectGetHeight(textView.bounds) + 1.0 ||
                              visibleBottom >= textView.contentSize.height - 48.0;
        // Never mutate TextKit while UIScrollView owns an active gesture or
        // while the reader is inspecting older output. The accumulator stays
        // bounded and the complete stream is already persisted to disk.
        if (textView.tracking || textView.dragging || textView.decelerating || !pinnedToBottom) {
            [self mosaic_scheduleLiveConsoleRetry];
            return;
        }
    }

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
    static NSString* const surfaceMarker = @"__MOSAIC_SURFACE__";
    static NSString* const qtWindowMarker = @"__MOSAIC_QT_WINDOW_SURFACE__";
    static NSString* const metalMarker = @"__MOSAIC_METAL_SURFACE__";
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
        [self mosaic_enqueueLiveConsoleText:MOSAICLiveConsoleDisplayText(batch)];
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

        // Hosted WebKit is another protocol record on the authoritative runner
        // output parser. The provider itself is compiled independently so
        // console/TextKit fixes do not drag the whole WebKit implementation into
        // this translation unit or require a competing output swizzle.
        if (MOSAICConsumeHostedWebViewRunnerLine(self, line)) {
            flushOrdinary();
            continue;
        }

        // Reuse PR #19's existing line parser and copy only what each metric
        // needs. Large UI JSON/frame paths never get duplicated into the HUD.
        if ([line hasPrefix:frameMarker]) appendHUDLine(frameMarker);
        else if ([line hasPrefix:surfaceMarker]) appendHUDLine(surfaceMarker);
        else if ([line hasPrefix:metalMarker]) appendHUDLine(metalMarker);
        else if ([line hasPrefix:qtWindowMarker]) appendHUDLine(line);
        else if ([line hasPrefix:marker]) appendHUDLine(marker);
        else if ([line hasPrefix:@"[MosaicRunner] heartbeat"] ||
                 [line hasPrefix:@"[MosaicRunner] slot="]) appendHUDLine(line);

        if ([line hasPrefix:frameMarker]) {
            flushOrdinary();
            NSString* framePath = [line substringFromIndex:frameMarker.length];
            [logManager appendLine:
                [NSString stringWithFormat:@"[MosaicHost] guest frame ricevuto: %@", framePath]
                          toSession:logSessionID];
            [self presentGuestFrameAtPath:framePath];
            continue;
        }

        if ([line hasPrefix:surfaceMarker]) {
            flushOrdinary();
            [self mosaic_presentGuestSurfaceAtPath:[line substringFromIndex:surfaceMarker.length]];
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

    if (textView.tracking || textView.dragging || textView.decelerating || !pinnedToBottom) {
        [self mosaic_enqueueLiveConsoleText:line];
        return;
    }

    NSString* addition = [line hasSuffix:@"\n"] ? line : [line stringByAppendingString:@"\n"];
    NSString* updated = [(textView.text ?: @"") stringByAppendingString:addition];
    if (updated.length > kMosaicLiveConsoleTextMaximumCharacters) {
        NSUInteger desiredStart = updated.length - kMosaicLiveConsoleTextMaximumCharacters;
        NSRange newline = [updated rangeOfString:@"\n" options:0
                                          range:NSMakeRange(desiredStart,
                                                            updated.length - desiredStart)];
        NSUInteger start = desiredStart;
        if (newline.location != NSNotFound && NSMaxRange(newline) < updated.length) {
            start = NSMaxRange(newline);
        }
        start = [updated rangeOfComposedCharacterSequenceAtIndex:start].location;
        updated = [updated substringFromIndex:start];
    }

    // Replace the bounded snapshot atomically. Avoid incremental prefix edits:
    // TextKit 1 may recalculate stale line fragments at endEditing while a
    // UIScrollView pan is ending on iPadOS 27.
    textView.text = updated;

    if (pinnedToBottom && textView.window != nil && updated.length > 0) {
        __weak UITextView* weakTextView = textView;
        dispatch_async(dispatch_get_main_queue(), ^{
            UITextView* liveTextView = weakTextView;
            if (liveTextView == nil || liveTextView.window == nil || liveTextView.tracking ||
                liveTextView.dragging || liveTextView.decelerating) return;
            CGFloat maximumY = MAX(-liveTextView.adjustedContentInset.top,
                liveTextView.contentSize.height - CGRectGetHeight(liveTextView.bounds) +
                liveTextView.adjustedContentInset.bottom);
            [liveTextView setContentOffset:CGPointMake(liveTextView.contentOffset.x, maximumY)
                                  animated:NO];
        });
    }
}

@end

NS_ASSUME_NONNULL_END
