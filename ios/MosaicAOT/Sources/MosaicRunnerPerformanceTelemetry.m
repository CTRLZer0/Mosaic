/*
 * Mosaic — isolated runner performance telemetry.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: low-frequency CPU sampling for the active guest process.
 * Changelog:
 * - 2026-08-30: harden C/Objective-C initialization and dispatch declarations.
 * - 2026-08-30: initial process CPU telemetry for the per-app performance HUD.
 */
#import <Foundation/Foundation.h>

#include <dispatch/dispatch.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <time.h>

static dispatch_source_t gMosaicPerformanceTimer;
static double gMosaicPreviousCPUSeconds = NAN;
static double gMosaicPreviousWallSeconds = NAN;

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
    // The extension can exist briefly while a request is still staging. Do not
    // emit telemetry until the runner has accepted an actual guest generation.
    if (getenv("MOSAIC_GUEST_FRAME_KEY") == NULL) return;

    const double cpuSeconds = MosaicRunnerCPUSeconds();
    const double wallSeconds = MosaicRunnerMonotonicSeconds();
    if (!isfinite(cpuSeconds) || !isfinite(wallSeconds)) return;

    if (isfinite(gMosaicPreviousCPUSeconds) && isfinite(gMosaicPreviousWallSeconds)) {
        const double cpuDelta = cpuSeconds - gMosaicPreviousCPUSeconds;
        const double wallDelta = wallSeconds - gMosaicPreviousWallSeconds;
        if (cpuDelta >= 0.0 && wallDelta > 0.0) {
            const double percent = (cpuDelta / wallDelta) * 100.0;
            // Keep the existing heartbeat prefix so the host can consume this
            // through the established runner-output path without a second IPC
            // channel. rss/avail remain owned by the normal Swift heartbeat.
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

    // Two seconds keeps the debug HUD useful while adding negligible work to
    // the runner. Frame-rate tracking itself is event-driven on the host.
    dispatch_source_set_timer(gMosaicPerformanceTimer,
                              dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC),
                              2 * NSEC_PER_SEC,
                              200 * NSEC_PER_MSEC);
    dispatch_source_set_event_handler(gMosaicPerformanceTimer, ^{
        MosaicRunnerPublishCPU();
    });
    dispatch_resume(gMosaicPerformanceTimer);
}
