/*
 * Mosaic — isolated runner process support.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: low-frequency CPU telemetry and native Apple guest bundle context.
 * Changelog:
 * - 2026-08-31: expose native guest main-bundle context for iOS/iPadOS execution.
 * - 2026-08-30: harden C/Objective-C initialization and dispatch declarations.
 * - 2026-08-30: initial process CPU telemetry for the per-app performance HUD.
 */
#import <Foundation/Foundation.h>
#import <objc/runtime.h>

#include <dispatch/dispatch.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <time.h>

static dispatch_source_t gMosaicPerformanceTimer;
static double gMosaicPreviousCPUSeconds = NAN;
static double gMosaicPreviousWallSeconds = NAN;
static NSBundle* gMosaicGuestMainBundle;

static NSBundle* MosaicRunnerGuestMainBundle(id self, SEL command) {
    (void)self;
    (void)command;
    return gMosaicGuestMainBundle;
}

/// Installs the staged native application bundle as the Foundation-visible
/// main bundle before its image is loaded. The runner process is generation
/// scoped and terminates with the guest, so this replacement never crosses an
/// application lease.
int MosaicRunnerInstallGuestMainBundle(const char* bundlePath) {
    if (bundlePath == NULL || bundlePath[0] == '\0') return 0;
    NSString* path = [NSString stringWithUTF8String:bundlePath];
    NSBundle* bundle = [NSBundle bundleWithPath:path];
    if (bundle == nil || bundle.bundleIdentifier.length == 0) return 0;

    Method mainBundleMethod = class_getClassMethod(NSBundle.class, @selector(mainBundle));
    if (mainBundleMethod == NULL) return 0;
    gMosaicGuestMainBundle = bundle;
    method_setImplementation(mainBundleMethod, (IMP)MosaicRunnerGuestMainBundle);
    return 1;
}

static double MosaicRunnerTimevalSeconds(struct timeval value) {
    return (double)value.tv_sec + (double)value.tv_usec / 1000000.0;
}

static double MosaicRunnerCPUSeconds(void) {
    struct rusage usage = {0};
    if (getrusage(RUSAGE_SELF, &usage) != 0) return NAN;
    return MosaicRunnerTimevalSeconds(usage.ru_utime) +
           MosaicRunnerTimevalSeconds(usage.ru_stime);
}

static double MosaicRunnerMonotonicSeconds(void) {
    struct timespec now = {0};
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return NAN;
    return (double)now.tv_sec + (double)now.tv_nsec / 1000000000.0;
}

static void MosaicRunnerPublishCPU(void) {
    if (getenv("MOSAIC_GUEST_FRAME_KEY") == NULL) return;

    const double cpuSeconds = MosaicRunnerCPUSeconds();
    const double wallSeconds = MosaicRunnerMonotonicSeconds();
    if (!isfinite(cpuSeconds) || !isfinite(wallSeconds)) return;

    if (isfinite(gMosaicPreviousCPUSeconds) && isfinite(gMosaicPreviousWallSeconds)) {
        const double cpuDelta = cpuSeconds - gMosaicPreviousCPUSeconds;
        const double wallDelta = wallSeconds - gMosaicPreviousWallSeconds;
        if (cpuDelta >= 0.0 && wallDelta > 0.0) {
            const double percent = (cpuDelta / wallDelta) * 100.0;
            fprintf(stderr, "[MosaicRunner] heartbeat cpu=%.1f source=performance-hud\n",
                    fmax(0.0, percent));
        }
    }

    gMosaicPreviousCPUSeconds = cpuSeconds;
    gMosaicPreviousWallSeconds = wallSeconds;
}

__attribute__((constructor))
static void MosaicRunnerStartPerformanceTelemetry(void) {
    dispatch_queue_t queue = dispatch_get_global_queue(QOS_CLASS_UTILITY, 0);
    gMosaicPerformanceTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
    if (gMosaicPerformanceTimer == NULL) return;

    dispatch_source_set_timer(gMosaicPerformanceTimer,
                              dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC),
                              2 * NSEC_PER_SEC,
                              200 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(gMosaicPerformanceTimer, ^{
        MosaicRunnerPublishCPU();
    });
    dispatch_resume(gMosaicPerformanceTimer);
}
