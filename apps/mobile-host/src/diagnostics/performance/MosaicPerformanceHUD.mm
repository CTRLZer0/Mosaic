/*
 * Mosaic — per-application performance HUD implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: low-overhead guest publication telemetry, runner heartbeat parsing and optional Mosaic host sampling.
 * Changelog:
 * - 2026-08-30: add independent background opacity/text color and release hidden Qt windows from frame tracking.
 * - 2026-08-30: make FPS batch-safe, remove per-frame heap allocations and track one Qt window.
 * - 2026-08-30: stop host polling/capture while disabled and clear stale samples on state changes.
 * - 2026-08-30: initial low-overhead HUD with three visual presets and live preference reload.
 */
#import "MosaicPerformanceHUD.h"

#import <QuartzCore/QuartzCore.h>
#import "MosaicLocalization.h"

#include <mach/mach.h>
#include <mach/task_info.h>
#include <math.h>
#include <stdlib.h>
#include <sys/resource.h>

NS_ASSUME_NONNULL_BEGIN

NSString* const MOSAICPerformanceHUDEnabledKey = @"MOSAICPerformanceHUDEnabled";
NSString* const MOSAICPerformanceHUDStyleKey = @"MOSAICPerformanceHUDStyle";
NSString* const MOSAICPerformanceHUDPositionKey = @"MOSAICPerformanceHUDPosition";
NSString* const MOSAICPerformanceHUDOpacityKey = @"MOSAICPerformanceHUDOpacity";
NSString* const MOSAICPerformanceHUDTextColorKey = @"MOSAICPerformanceHUDTextColor";
NSString* const MOSAICPerformanceHUDShowFPSKey = @"MOSAICPerformanceHUDShowFPS";
NSString* const MOSAICPerformanceHUDShowFrameTimeKey = @"MOSAICPerformanceHUDShowFrameTime";
NSString* const MOSAICPerformanceHUDShowGuestCPUKey = @"MOSAICPerformanceHUDShowGuestCPU";
NSString* const MOSAICPerformanceHUDShowGuestMemoryKey = @"MOSAICPerformanceHUDShowGuestMemory";
NSString* const MOSAICPerformanceHUDShowAvailableMemoryKey = @"MOSAICPerformanceHUDShowAvailableMemory";
NSString* const MOSAICPerformanceHUDShowRunnerKey = @"MOSAICPerformanceHUDShowRunner";
NSString* const MOSAICPerformanceHUDShowMosaicKey = @"MOSAICPerformanceHUDShowMosaic";
NSString* const MOSAICPerformanceHUDRefreshRateKey = @"MOSAICPerformanceHUDRefreshRate";
NSNotificationName const MOSAICPerformanceHUDPreferencesDidChangeNotification =
    @"MOSAICPerformanceHUDPreferencesDidChangeNotification";

static NSString* const kMosaicFrameMarker = @"__MOSAIC_FRAME__";
static NSString* const kMosaicMetalMarker = @"__MOSAIC_METAL_SURFACE__";
static NSString* const kMosaicQtWindowMarker = @"__MOSAIC_QT_WINDOW_SURFACE__";
static NSString* const kMosaicUIMarker = @"__MOSAIC_UI__";

static void MOSAICRegisterPerformanceHUDDefaults(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        [NSUserDefaults.standardUserDefaults registerDefaults:@{
            MOSAICPerformanceHUDEnabledKey : @NO,
            MOSAICPerformanceHUDStyleKey : @(MOSAICPerformanceHUDStyleNVIDIA),
            MOSAICPerformanceHUDPositionKey : @(MOSAICPerformanceHUDPositionTopLeft),
            MOSAICPerformanceHUDOpacityKey : @1.0,
            MOSAICPerformanceHUDTextColorKey : @(MOSAICPerformanceHUDTextColorAutomatic),
            MOSAICPerformanceHUDShowFPSKey : @YES,
            MOSAICPerformanceHUDShowFrameTimeKey : @YES,
            MOSAICPerformanceHUDShowGuestCPUKey : @YES,
            MOSAICPerformanceHUDShowGuestMemoryKey : @YES,
            MOSAICPerformanceHUDShowAvailableMemoryKey : @NO,
            MOSAICPerformanceHUDShowRunnerKey : @NO,
            MOSAICPerformanceHUDShowMosaicKey : @NO,
            MOSAICPerformanceHUDRefreshRateKey : @2,
        }];
    });
}

static double MOSAICNumberAfterToken(NSString* line, NSString* token) {
    NSRange tokenRange = [line rangeOfString:token];
    if (tokenRange.location == NSNotFound) return NAN;
    NSUInteger cursor = NSMaxRange(tokenRange);
    NSUInteger start = cursor;
    while (cursor < line.length) {
        unichar c = [line characterAtIndex:cursor];
        if ((c >= '0' && c <= '9') || c == '.' || c == '-') {
            ++cursor;
            continue;
        }
        break;
    }
    if (cursor == start) return NAN;
    return [[line substringWithRange:NSMakeRange(start, cursor - start)] doubleValue];
}

static double MOSAICTimevalSeconds(struct timeval value) {
    return (double)value.tv_sec + (double)value.tv_usec / 1000000.0;
}

static double MOSAICCurrentProcessCPUSeconds(void) {
    struct rusage usage = {0};
    if (getrusage(RUSAGE_SELF, &usage) != 0) return NAN;
    return MOSAICTimevalSeconds(usage.ru_utime) + MOSAICTimevalSeconds(usage.ru_stime);
}

static NSUInteger MOSAICCurrentProcessRSSMB(void) {
    mach_task_basic_info_data_t info = {};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    kern_return_t kr = task_info(mach_task_self_, MACH_TASK_BASIC_INFO,
                                 reinterpret_cast<task_info_t>(&info), &count);
    if (kr != KERN_SUCCESS) return 0;
    return (NSUInteger)(info.resident_size / (1024ull * 1024ull));
}

@interface MosaicPerformanceHUDView ()
@property(nonatomic, copy) NSString* appName;
@property(nonatomic, assign) BOOL previewMode;
@property(nonatomic, assign) BOOL telemetryEnabled;
@property(nonatomic, strong) UIView* cardView;
@property(nonatomic, strong, nullable) UIVisualEffectView* blurView;
@property(nonatomic, strong) UIView* accentView;
@property(nonatomic, strong) UILabel* titleLabel;
@property(nonatomic, strong) UILabel* metricsLabel;
@property(nonatomic, strong) UILabel* mosaicLabel;
@property(nonatomic, strong) UIStackView* textStack;
@property(nonatomic, assign) CFTimeInterval frameWindowStart;
@property(nonatomic, assign) NSUInteger frameWindowCount;
@property(nonatomic, assign) double measuredFPS;
@property(nonatomic, assign) CFTimeInterval lastFrameTime;
@property(nonatomic, assign) uint64_t trackedQtWindowID;
- (void)noteFramePublishedAt:(CFTimeInterval)now;
@property(nonatomic, assign) double guestCPUPercent;
@property(nonatomic, assign) NSUInteger guestRSSMB;
@property(nonatomic, assign) NSUInteger guestAvailableMB;
@property(nonatomic, assign) NSInteger runnerSlot;
@property(nonatomic, assign) unsigned long long runnerGeneration;
@property(nonatomic, assign) double hostCPUPercent;
@property(nonatomic, assign) NSUInteger hostRSSMB;
@property(nonatomic, assign) double previousHostCPUSeconds;
@property(nonatomic, assign) CFTimeInterval previousHostSampleTime;
@property(nonatomic, strong, nullable) NSTimer* refreshTimer;
@property(nonatomic, strong) NSArray<NSLayoutConstraint*>* positionConstraints;
@property(nonatomic, assign) MOSAICPerformanceHUDStyle style;
@property(nonatomic, assign) MOSAICPerformanceHUDPosition position;
@end

@implementation MosaicPerformanceHUDView

- (instancetype)initWithAppName:(NSString*)appName previewMode:(BOOL)previewMode {
    self = [super initWithFrame:CGRectZero];
    if (self == nil) return nil;
    MOSAICRegisterPerformanceHUDDefaults();
    _appName = appName.length > 0 ? [appName copy] : @"Guest";
    _previewMode = previewMode;
    _guestCPUPercent = NAN;
    _runnerSlot = -1;
    _hostCPUPercent = NAN;
    _previousHostCPUSeconds = NAN;
    self.backgroundColor = UIColor.clearColor;
    self.userInteractionEnabled = NO;
    self.accessibilityElementsHidden = YES;
    self.translatesAutoresizingMaskIntoConstraints = NO;
    [self buildViews];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(preferencesDidChange:)
                                               name:MOSAICPerformanceHUDPreferencesDidChangeNotification
                                             object:nil];
    [self reloadPreferences];
    return self;
}

- (void)dealloc {
    [self.refreshTimer invalidate];
    [NSNotificationCenter.defaultCenter removeObserver:self];
}

- (void)buildViews {
    self.cardView = [[UIView alloc] initWithFrame:CGRectZero];
    self.cardView.translatesAutoresizingMaskIntoConstraints = NO;
    self.cardView.layer.masksToBounds = YES;
    [self addSubview:self.cardView];

    self.accentView = [[UIView alloc] initWithFrame:CGRectZero];
    self.accentView.translatesAutoresizingMaskIntoConstraints = NO;
    [self.cardView addSubview:self.accentView];

    self.titleLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.titleLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.titleLabel.text = self.appName;
    self.titleLabel.adjustsFontSizeToFitWidth = YES;
    self.titleLabel.minimumScaleFactor = 0.75;

    self.metricsLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.metricsLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.metricsLabel.numberOfLines = 0;
    self.metricsLabel.adjustsFontSizeToFitWidth = YES;
    self.metricsLabel.minimumScaleFactor = 0.72;

    self.mosaicLabel = [[UILabel alloc] initWithFrame:CGRectZero];
    self.mosaicLabel.translatesAutoresizingMaskIntoConstraints = NO;
    self.mosaicLabel.numberOfLines = 1;

    self.textStack = [[UIStackView alloc] initWithArrangedSubviews:@[
        self.titleLabel, self.metricsLabel, self.mosaicLabel
    ]];
    self.textStack.translatesAutoresizingMaskIntoConstraints = NO;
    self.textStack.axis = UILayoutConstraintAxisVertical;
    self.textStack.spacing = 3.0;
    self.textStack.alignment = UIStackViewAlignmentFill;
    [self.cardView addSubview:self.textStack];

    [NSLayoutConstraint activateConstraints:@[
        [self.textStack.leadingAnchor constraintEqualToAnchor:self.cardView.leadingAnchor constant:14.0],
        [self.textStack.trailingAnchor constraintEqualToAnchor:self.cardView.trailingAnchor constant:-14.0],
        [self.textStack.topAnchor constraintEqualToAnchor:self.cardView.topAnchor constant:10.0],
        [self.textStack.bottomAnchor constraintEqualToAnchor:self.cardView.bottomAnchor constant:-10.0],
        [self.cardView.widthAnchor constraintLessThanOrEqualToConstant:540.0],
        [self.accentView.leadingAnchor constraintEqualToAnchor:self.cardView.leadingAnchor],
        [self.accentView.topAnchor constraintEqualToAnchor:self.cardView.topAnchor],
        [self.accentView.bottomAnchor constraintEqualToAnchor:self.cardView.bottomAnchor],
        [self.accentView.widthAnchor constraintEqualToConstant:3.0],
    ]];
}

- (void)preferencesDidChange:(NSNotification*)notification {
    (void)notification;
    [self reloadPreferences];
}

- (void)resetRollingSamples {
    self.frameWindowStart = 0.0;
    self.frameWindowCount = 0;
    self.measuredFPS = 0.0;
    self.lastFrameTime = 0.0;
    self.trackedQtWindowID = 0;
    self.guestCPUPercent = NAN;
    self.guestRSSMB = 0;
    self.guestAvailableMB = 0;
    self.runnerSlot = -1;
    self.runnerGeneration = 0;
}

- (void)reloadPreferences {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    BOOL wasEnabled = self.telemetryEnabled;
    BOOL enabled = self.previewMode || [defaults boolForKey:MOSAICPerformanceHUDEnabledKey];
    self.telemetryEnabled = enabled;
    self.style = (MOSAICPerformanceHUDStyle)[defaults integerForKey:MOSAICPerformanceHUDStyleKey];
    self.position = (MOSAICPerformanceHUDPosition)[defaults integerForKey:MOSAICPerformanceHUDPositionKey];
    self.hidden = !enabled;

    if (wasEnabled && !enabled) [self resetRollingSamples];
    if (![defaults boolForKey:MOSAICPerformanceHUDShowMosaicKey]) {
        self.hostCPUPercent = NAN;
        self.hostRSSMB = 0;
        self.previousHostCPUSeconds = NAN;
        self.previousHostSampleTime = 0.0;
    }

    [self applyStyle];
    [self applyPosition];
    [self configureRefreshTimer];
    if (enabled) [self refreshText];
}

- (void)configureRefreshTimer {
    [self.refreshTimer invalidate];
    self.refreshTimer = nil;
    if (!self.telemetryEnabled) return;

    NSInteger rate = [NSUserDefaults.standardUserDefaults integerForKey:MOSAICPerformanceHUDRefreshRateKey];
    if (rate != 1 && rate != 2 && rate != 4) rate = 2;
    NSTimeInterval interval = 1.0 / (double)rate;
    self.refreshTimer = [NSTimer scheduledTimerWithTimeInterval:interval
                                                        target:self
                                                      selector:@selector(refreshTimerFired:)
                                                      userInfo:nil
                                                       repeats:YES];
    self.refreshTimer.tolerance = MIN(0.1, interval * 0.20);
}

- (void)refreshTimerFired:(NSTimer*)timer {
    (void)timer;
    if (self.telemetryEnabled) [self refreshText];
}

- (UIColor* _Nullable)configuredTextColor {
    switch ((MOSAICPerformanceHUDTextColor)[NSUserDefaults.standardUserDefaults
        integerForKey:MOSAICPerformanceHUDTextColorKey]) {
        case MOSAICPerformanceHUDTextColorWhite: return UIColor.whiteColor;
        case MOSAICPerformanceHUDTextColorGreen: return UIColor.systemGreenColor;
        case MOSAICPerformanceHUDTextColorCyan: return UIColor.systemCyanColor;
        case MOSAICPerformanceHUDTextColorAmber: return UIColor.systemOrangeColor;
        case MOSAICPerformanceHUDTextColorAutomatic:
        default: return nil;
    }
}

- (void)applyStyle {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    CGFloat backgroundOpacity = (CGFloat)[defaults doubleForKey:MOSAICPerformanceHUDOpacityKey];
    backgroundOpacity = MIN(MAX(backgroundOpacity, 0.20), 1.0);

    [self.blurView removeFromSuperview];
    self.blurView = nil;
    self.cardView.backgroundColor = UIColor.clearColor;
    self.cardView.layer.borderWidth = 0.0;
    self.cardView.layer.borderColor = UIColor.clearColor.CGColor;
    self.accentView.hidden = YES;
    self.accentView.alpha = backgroundOpacity;
    self.textStack.spacing = 3.0;

    self.metricsLabel.font = [UIFont monospacedDigitSystemFontOfSize:12.5 weight:UIFontWeightSemibold];
    self.mosaicLabel.font = [UIFont monospacedDigitSystemFontOfSize:10.5 weight:UIFontWeightMedium];
    self.titleLabel.font = [UIFont systemFontOfSize:11.0 weight:UIFontWeightBold];
    self.titleLabel.textColor = UIColor.whiteColor;
    self.metricsLabel.textColor = UIColor.whiteColor;
    self.mosaicLabel.textColor = [UIColor colorWithWhite:0.78 alpha:1.0];

    switch (self.style) {
        case MOSAICPerformanceHUDStyleAppleGlass: {
            UIBlurEffect* effect = [UIBlurEffect effectWithStyle:UIBlurEffectStyleSystemChromeMaterialDark];
            UIVisualEffectView* blur = [[UIVisualEffectView alloc] initWithEffect:effect];
            blur.translatesAutoresizingMaskIntoConstraints = NO;
            blur.userInteractionEnabled = NO;
            blur.alpha = backgroundOpacity;
            [self.cardView insertSubview:blur atIndex:0];
            [NSLayoutConstraint activateConstraints:@[
                [blur.leadingAnchor constraintEqualToAnchor:self.cardView.leadingAnchor],
                [blur.trailingAnchor constraintEqualToAnchor:self.cardView.trailingAnchor],
                [blur.topAnchor constraintEqualToAnchor:self.cardView.topAnchor],
                [blur.bottomAnchor constraintEqualToAnchor:self.cardView.bottomAnchor],
            ]];
            self.blurView = blur;
            self.cardView.layer.cornerRadius = 18.0;
            self.cardView.layer.cornerCurve = kCACornerCurveContinuous;
            self.cardView.layer.borderWidth = 0.5;
            self.cardView.layer.borderColor = [UIColor colorWithWhite:1.0 alpha:0.18 * backgroundOpacity].CGColor;
            self.titleLabel.font = [UIFont systemFontOfSize:12.0 weight:UIFontWeightSemibold];
            self.metricsLabel.font = [UIFont monospacedDigitSystemFontOfSize:13.0 weight:UIFontWeightMedium];
            self.mosaicLabel.textColor = [UIColor colorWithWhite:0.80 alpha:1.0];
            self.textStack.spacing = 5.0;
            break;
        }
        case MOSAICPerformanceHUDStyleMinimal:
            self.cardView.backgroundColor = [UIColor colorWithWhite:0.02 alpha:0.64 * backgroundOpacity];
            self.cardView.layer.cornerRadius = 10.0;
            self.cardView.layer.cornerCurve = kCACornerCurveContinuous;
            self.titleLabel.hidden = YES;
            self.mosaicLabel.textColor = [UIColor colorWithWhite:0.74 alpha:1.0];
            self.metricsLabel.font = [UIFont monospacedDigitSystemFontOfSize:11.5 weight:UIFontWeightMedium];
            break;
        case MOSAICPerformanceHUDStyleNVIDIA:
        default:
            self.cardView.backgroundColor = [UIColor colorWithWhite:0.02 alpha:0.88 * backgroundOpacity];
            self.cardView.layer.cornerRadius = 8.0;
            self.cardView.layer.cornerCurve = kCACornerCurveContinuous;
            self.accentView.hidden = NO;
            self.accentView.backgroundColor = UIColor.systemGreenColor;
            self.titleLabel.textColor = UIColor.systemGreenColor;
            self.titleLabel.font = [UIFont systemFontOfSize:10.5 weight:UIFontWeightHeavy];
            self.metricsLabel.font = [UIFont monospacedDigitSystemFontOfSize:12.0 weight:UIFontWeightSemibold];
            break;
    }
    if (self.style != MOSAICPerformanceHUDStyleMinimal) self.titleLabel.hidden = NO;

    UIColor* textColor = [self configuredTextColor];
    if (textColor != nil) {
        self.titleLabel.textColor = textColor;
        self.metricsLabel.textColor = textColor;
        self.mosaicLabel.textColor = [textColor colorWithAlphaComponent:0.82];
    }
}

- (void)applyPosition {
    [NSLayoutConstraint deactivateConstraints:self.positionConstraints ?: @[]];
    UILayoutGuide* safe = self.safeAreaLayoutGuide;
    NSMutableArray<NSLayoutConstraint*>* constraints = [NSMutableArray array];
    switch (self.position) {
        case MOSAICPerformanceHUDPositionTopRight:
            [constraints addObject:[self.cardView.topAnchor constraintEqualToAnchor:safe.topAnchor constant:12.0]];
            [constraints addObject:[self.cardView.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12.0]];
            break;
        case MOSAICPerformanceHUDPositionBottomLeft:
            [constraints addObject:[self.cardView.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-12.0]];
            [constraints addObject:[self.cardView.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12.0]];
            break;
        case MOSAICPerformanceHUDPositionBottomRight:
            [constraints addObject:[self.cardView.bottomAnchor constraintEqualToAnchor:safe.bottomAnchor constant:-12.0]];
            [constraints addObject:[self.cardView.trailingAnchor constraintEqualToAnchor:safe.trailingAnchor constant:-12.0]];
            break;
        case MOSAICPerformanceHUDPositionTopLeft:
        default:
            [constraints addObject:[self.cardView.topAnchor constraintEqualToAnchor:safe.topAnchor constant:12.0]];
            [constraints addObject:[self.cardView.leadingAnchor constraintEqualToAnchor:safe.leadingAnchor constant:12.0]];
            break;
    }
    [constraints addObject:[self.cardView.leadingAnchor constraintGreaterThanOrEqualToAnchor:safe.leadingAnchor constant:8.0]];
    [constraints addObject:[self.cardView.trailingAnchor constraintLessThanOrEqualToAnchor:safe.trailingAnchor constant:-8.0]];
    self.positionConstraints = constraints;
    [NSLayoutConstraint activateConstraints:constraints];
}

- (void)notePresentedFrame {
    [self noteFramePublishedAt:CACurrentMediaTime()];
}

- (void)noteGuestOutput:(NSString*)output {
    if (!self.telemetryEnabled || output.length == 0) return;
    if (!NSThread.isMainThread) {
        NSString* copy = [output copy];
        __weak __typeof__(self) weakSelf = self;
        dispatch_async(dispatch_get_main_queue(), ^{ [weakSelf noteGuestOutput:copy]; });
        return;
    }

    NSArray<NSString*>* lines = [output componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet];
    for (NSString* line in lines) {
        if (line.length == 0) continue;
        CFTimeInterval now = CACurrentMediaTime();
        if ([line hasPrefix:kMosaicFrameMarker] ||
            [line hasPrefix:kMosaicMetalMarker] ||
            [line hasPrefix:kMosaicUIMarker]) {
            [self noteFramePublishedAt:now];
        } else if ([line hasPrefix:kMosaicQtWindowMarker]) {
            [self noteQtWindowLine:line atTime:now];
        }

        if ([line hasPrefix:@"[MosaicRunner] heartbeat"]) {
            double cpu = MOSAICNumberAfterToken(line, @"cpu=");
            double rss = MOSAICNumberAfterToken(line, @"rss=");
            double available = MOSAICNumberAfterToken(line, @"avail=");
            if (isfinite(cpu)) self.guestCPUPercent = MAX(0.0, cpu);
            if (isfinite(rss) && rss >= 0.0) self.guestRSSMB = (NSUInteger)llround(rss);
            if (isfinite(available) && available >= 0.0) self.guestAvailableMB = (NSUInteger)llround(available);
        }
        if ([line hasPrefix:@"[MosaicRunner] slot="]) {
            double slot = MOSAICNumberAfterToken(line, @"slot=");
            double generation = MOSAICNumberAfterToken(line, @"generation=");
            if (isfinite(slot)) self.runnerSlot = (NSInteger)slot;
            if (isfinite(generation) && generation >= 0.0)
                self.runnerGeneration = (unsigned long long)llround(generation);
        }
    }
}

- (void)noteQtWindowLine:(NSString*)line atTime:(CFTimeInterval)now {
    NSArray<NSString*>* fields = [[line substringFromIndex:kMosaicQtWindowMarker.length]
        componentsSeparatedByString:@","];
    if (fields.count < 12) {
        [self noteFramePublishedAt:now];
        return;
    }

    uint64_t windowID = strtoull(fields[4].UTF8String, NULL, 10);
    BOOL visible = strtol(fields[10].UTF8String, NULL, 10) != 0;
    BOOL alive = strtol(fields[11].UTF8String, NULL, 10) != 0;
    if (windowID == 0) return;

    if (self.trackedQtWindowID == windowID && (!alive || !visible)) {
        self.trackedQtWindowID = 0;
        return;
    }
    if (self.trackedQtWindowID == 0 && visible && alive) self.trackedQtWindowID = windowID;
    if (self.trackedQtWindowID == windowID && visible && alive) [self noteFramePublishedAt:now];
}

- (void)noteFramePublishedAt:(CFTimeInterval)now {
    if (self.lastFrameTime > 0.0 && now - self.lastFrameTime > 2.0) {
        self.frameWindowStart = now;
        self.frameWindowCount = 0;
        self.measuredFPS = 0.0;
    }
    self.lastFrameTime = now;
    if (self.frameWindowStart <= 0.0) self.frameWindowStart = now;
    ++self.frameWindowCount;

    CFTimeInterval elapsed = now - self.frameWindowStart;
    if (elapsed >= 1.0) {
        self.measuredFPS = (double)self.frameWindowCount / elapsed;
        self.frameWindowStart = now;
        self.frameWindowCount = 0;
    }
}

- (double)rollingFPSAt:(CFTimeInterval)now {
    if (self.previewMode) return 60.0;
    if (self.lastFrameTime <= 0.0 || now - self.lastFrameTime > 2.0) return 0.0;
    return self.measuredFPS;
}

- (void)sampleHostMetricsAt:(CFTimeInterval)now {
    if (self.previewMode) {
        self.hostCPUPercent = 7.8;
        self.hostRSSMB = 214;
        return;
    }
    double cpuSeconds = MOSAICCurrentProcessCPUSeconds();
    self.hostRSSMB = MOSAICCurrentProcessRSSMB();
    if (!isfinite(cpuSeconds)) return;
    if (self.previousHostSampleTime > 0.0 && now > self.previousHostSampleTime &&
        isfinite(self.previousHostCPUSeconds)) {
        double wall = now - self.previousHostSampleTime;
        double delta = cpuSeconds - self.previousHostCPUSeconds;
        if (delta >= 0.0 && wall > 0.0) self.hostCPUPercent = (delta / wall) * 100.0;
    }
    self.previousHostCPUSeconds = cpuSeconds;
    self.previousHostSampleTime = now;
}

- (void)refreshText {
    if (!self.telemetryEnabled) return;
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    CFTimeInterval now = CACurrentMediaTime();
    if ([defaults boolForKey:MOSAICPerformanceHUDShowMosaicKey]) [self sampleHostMetricsAt:now];

    double fps = [self rollingFPSAt:now];
    double frameMS = fps > 0.0 ? 1000.0 / fps : NAN;
    double guestCPU = self.previewMode ? 38.4 : self.guestCPUPercent;
    NSUInteger guestRSS = self.previewMode ? 842 : self.guestRSSMB;
    NSUInteger available = self.previewMode ? 3240 : self.guestAvailableMB;
    NSInteger slot = self.previewMode ? 1 : self.runnerSlot;
    unsigned long long generation = self.previewMode ? 12 : self.runnerGeneration;

    NSMutableArray<NSString*>* metrics = [NSMutableArray array];
    if ([defaults boolForKey:MOSAICPerformanceHUDShowFPSKey])
        [metrics addObject:MOSAICLF(@"performance.hud.fps_format", fps)];
    if ([defaults boolForKey:MOSAICPerformanceHUDShowFrameTimeKey])
        [metrics addObject:isfinite(frameMS)
            ? MOSAICLF(@"performance.hud.frame_time_format", frameMS) : MOSAICL(@"performance.hud.frame_time_unavailable")];
    if ([defaults boolForKey:MOSAICPerformanceHUDShowGuestCPUKey])
        [metrics addObject:isfinite(guestCPU)
            ? MOSAICLF(@"performance.hud.cpu_format", guestCPU) : MOSAICL(@"performance.hud.cpu_unavailable")];
    if ([defaults boolForKey:MOSAICPerformanceHUDShowGuestMemoryKey])
        [metrics addObject:guestRSS > 0
            ? MOSAICLF(@"performance.hud.ram_format", (unsigned long)guestRSS) : MOSAICL(@"performance.hud.ram_unavailable")];
    if ([defaults boolForKey:MOSAICPerformanceHUDShowAvailableMemoryKey])
        [metrics addObject:available > 0
            ? MOSAICLF(@"performance.hud.free_format", (unsigned long)available) : MOSAICL(@"performance.hud.free_unavailable")];
    if ([defaults boolForKey:MOSAICPerformanceHUDShowRunnerKey]) {
        [metrics addObject:slot >= 0
            ? MOSAICLF(@"performance.hud.runner_format", (long)slot, generation) : MOSAICL(@"performance.hud.runner_unavailable")];
    }

    NSString* separator = self.style == MOSAICPerformanceHUDStyleAppleGlass ? @"   " : @"  |  ";
    self.titleLabel.text = self.style == MOSAICPerformanceHUDStyleNVIDIA
        ? self.appName.uppercaseString : self.appName;
    self.metricsLabel.text = metrics.count > 0 ? [metrics componentsJoinedByString:separator] : MOSAICL(@"performance.hud.title");

    BOOL showMosaic = [defaults boolForKey:MOSAICPerformanceHUDShowMosaicKey];
    self.mosaicLabel.hidden = !showMosaic;
    if (showMosaic) {
        NSString* cpu = isfinite(self.hostCPUPercent)
            ? [NSString stringWithFormat:@"%.1f%%", self.hostCPUPercent] : @"—";
        NSString* ram = self.hostRSSMB > 0
            ? [NSString stringWithFormat:@"%lu MB", (unsigned long)self.hostRSSMB] : @"—";
        self.mosaicLabel.text = MOSAICLF(@"performance.hud.mosaic_format", cpu, ram);
    }
}

@end

NS_ASSUME_NONNULL_END
