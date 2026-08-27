/*
 * Mosaic — CoreVideo display-link compatibility shim
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS reimplementation of the macOS CVDisplayLink subset.
 * Changelog:
 * - 2026-08-27 — add a typed, timer-backed CVDisplayLink implementation.
 */

#import <CoreFoundation/CoreFoundation.h>
#import <dispatch/dispatch.h>

#include "MosaicCoreVideoCompat.h"

#include <mach/mach_time.h>
#include <pthread.h>
#include <stdlib.h>

static const CGDirectDisplayID kMosaicDisplayID = 1;
static const int32_t kMosaicRefreshRate = 120;

struct MosaicCVDisplayLink {
    pthread_mutex_t lock;
    uint32_t referenceCount;
    CGDirectDisplayID displayID;
    Boolean running;
    MosaicCVDisplayLinkOutputCallback callback;
    void* callbackContext;
    dispatch_source_t timer;
    dispatch_queue_t queue;
    uint64_t frameNumber;
};

static CVTimeStamp mosaicTimestamp(MosaicCVDisplayLink* link) {
    const uint64_t hostTime = mach_absolute_time();
    CVTimeStamp timestamp = {0};
    timestamp.version = 0;
    timestamp.videoTimeScale = kMosaicRefreshRate;
    timestamp.videoTime = (int64_t)link->frameNumber;
    timestamp.hostTime = hostTime;
    timestamp.rateScalar = 1.0;
    timestamp.videoRefreshPeriod = 1;
    timestamp.flags = kCVTimeStampVideoHostTimeValid |
                      kCVTimeStampVideoRefreshPeriodValid |
                      kCVTimeStampRateScalarValid;
    return timestamp;
}

static void mosaicDisplayLinkReleaseInternal(MosaicCVDisplayLink* link);

static void mosaicDisplayLinkRetainInternal(MosaicCVDisplayLink* link) {
    pthread_mutex_lock(&link->lock);
    link->referenceCount += 1;
    pthread_mutex_unlock(&link->lock);
}

static void mosaicDisplayLinkFire(MosaicCVDisplayLink* link) {
    pthread_mutex_lock(&link->lock);
    if (!link->running) {
        pthread_mutex_unlock(&link->lock);
        return;
    }
    link->frameNumber += 1;
    const CVTimeStamp timestamp = mosaicTimestamp(link);
    MosaicCVDisplayLinkOutputCallback callback = link->callback;
    void* context = link->callbackContext;
    pthread_mutex_unlock(&link->lock);

    if (callback != NULL) {
        CVOptionFlags flagsOut = 0;
        callback(link, &timestamp, &timestamp, 0, &flagsOut, context);
    }
}

static CVReturn mosaicDisplayLinkCreate(CGDirectDisplayID displayID,
                                        CVDisplayLinkRef* displayLinkOut) {
    if (displayLinkOut == NULL) return kCVReturnInvalidArgument;
    *displayLinkOut = NULL;
    if (displayID == 0) return kCVReturnInvalidDisplay;

    MosaicCVDisplayLink* link = calloc(1, sizeof(*link));
    if (link == NULL) return kCVReturnAllocationFailed;
    pthread_mutex_init(&link->lock, NULL);
    link->referenceCount = 1;
    link->displayID = displayID;
    link->queue = dispatch_queue_create("dev.mosaic.corevideo.display-link",
                                        DISPATCH_QUEUE_SERIAL);
    if (link->queue == NULL) {
        pthread_mutex_destroy(&link->lock);
        free(link);
        return kCVReturnAllocationFailed;
    }
    *displayLinkOut = link;
    return kCVReturnSuccess;
}

static void mosaicDisplayLinkReleaseInternal(MosaicCVDisplayLink* link) {
    if (link == NULL) return;
    Boolean destroy = false;
    pthread_mutex_lock(&link->lock);
    if (link->referenceCount > 0) link->referenceCount -= 1;
    destroy = link->referenceCount == 0;
    pthread_mutex_unlock(&link->lock);
    if (!destroy) return;

    pthread_mutex_destroy(&link->lock);
#if !OS_OBJECT_USE_OBJC
    if (link->queue != NULL) dispatch_release(link->queue);
#endif
    free(link);
}

__attribute__((visibility("default")))
CFTypeID CVDisplayLinkGetTypeID(void) {
    return CFGetTypeID(CFSTR("MosaicCVDisplayLink"));
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkCreateWithCGDisplays(CGDirectDisplayID* displayArray,
                                            CFIndex count,
                                            CVDisplayLinkRef* displayLinkOut) {
    if (displayArray == NULL || count <= 0) return kCVReturnInvalidArgument;
    return mosaicDisplayLinkCreate(displayArray[0], displayLinkOut);
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkCreateWithOpenGLDisplayMask(CGOpenGLDisplayMask mask,
                                                  CVDisplayLinkRef* displayLinkOut) {
    (void)mask;
    return mosaicDisplayLinkCreate(kMosaicDisplayID, displayLinkOut);
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkCreateWithCGDisplay(CGDirectDisplayID displayID,
                                          CVDisplayLinkRef* displayLinkOut) {
    return mosaicDisplayLinkCreate(displayID, displayLinkOut);
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkCreateWithActiveCGDisplays(CVDisplayLinkRef* displayLinkOut) {
    return mosaicDisplayLinkCreate(kMosaicDisplayID, displayLinkOut);
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkSetCurrentCGDisplay(CVDisplayLinkRef displayLink,
                                          CGDirectDisplayID displayID) {
    if (displayLink == NULL || displayID == 0) return kCVReturnInvalidArgument;
    pthread_mutex_lock(&displayLink->lock);
    displayLink->displayID = displayID;
    pthread_mutex_unlock(&displayLink->lock);
    return kCVReturnSuccess;
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkSetCurrentCGDisplayFromOpenGLContext(
    CVDisplayLinkRef displayLink, void* context, void* pixelFormat) {
    (void)context;
    (void)pixelFormat;
    return displayLink == NULL ? kCVReturnInvalidArgument : kCVReturnSuccess;
}

__attribute__((visibility("default")))
CGDirectDisplayID CVDisplayLinkGetCurrentCGDisplay(CVDisplayLinkRef displayLink) {
    if (displayLink == NULL) return 0;
    pthread_mutex_lock(&displayLink->lock);
    CGDirectDisplayID displayID = displayLink->displayID;
    pthread_mutex_unlock(&displayLink->lock);
    return displayID;
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkSetOutputCallback(CVDisplayLinkRef displayLink,
                                         MosaicCVDisplayLinkOutputCallback callback,
                                         void* userInfo) {
    if (displayLink == NULL) return kCVReturnInvalidArgument;
    pthread_mutex_lock(&displayLink->lock);
    displayLink->callback = callback;
    displayLink->callbackContext = userInfo;
    pthread_mutex_unlock(&displayLink->lock);
    return kCVReturnSuccess;
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkSetOutputHandler(CVDisplayLinkRef displayLink,
                                        MosaicCVDisplayLinkOutputHandler handler) {
    (void)handler;
    return displayLink == NULL ? kCVReturnInvalidArgument : kCVReturnUnsupported;
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkStart(CVDisplayLinkRef displayLink) {
    if (displayLink == NULL) return kCVReturnInvalidArgument;
    pthread_mutex_lock(&displayLink->lock);
    if (displayLink->running) {
        pthread_mutex_unlock(&displayLink->lock);
        return kCVReturnDisplayLinkAlreadyRunning;
    }
    if (displayLink->callback == NULL) {
        pthread_mutex_unlock(&displayLink->lock);
        return kCVReturnDisplayLinkCallbacksNotSet;
    }

    dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER,
                                                       0, 0, displayLink->queue);
    if (timer == NULL) {
        pthread_mutex_unlock(&displayLink->lock);
        return kCVReturnAllocationFailed;
    }
    displayLink->timer = timer;
    displayLink->running = true;
    // The timer owns one reference until its cancellation handler runs.
    displayLink->referenceCount += 1;
    pthread_mutex_unlock(&displayLink->lock);

    dispatch_source_set_event_handler(timer, ^{
        mosaicDisplayLinkFire(displayLink);
    });
    dispatch_source_set_cancel_handler(timer, ^{
        mosaicDisplayLinkReleaseInternal(displayLink);
    });
    const uint64_t interval = NSEC_PER_SEC / kMosaicRefreshRate;
    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 0),
                              interval, interval / 10);
    dispatch_resume(timer);
    return kCVReturnSuccess;
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkStop(CVDisplayLinkRef displayLink) {
    if (displayLink == NULL) return kCVReturnInvalidArgument;
    pthread_mutex_lock(&displayLink->lock);
    if (!displayLink->running) {
        pthread_mutex_unlock(&displayLink->lock);
        return kCVReturnDisplayLinkNotRunning;
    }
    displayLink->running = false;
    dispatch_source_t timer = displayLink->timer;
    displayLink->timer = NULL;
    pthread_mutex_unlock(&displayLink->lock);
    dispatch_source_cancel(timer);
    return kCVReturnSuccess;
}

__attribute__((visibility("default")))
CVTime CVDisplayLinkGetNominalOutputVideoRefreshPeriod(CVDisplayLinkRef displayLink) {
    (void)displayLink;
    CVTime time = {1, kMosaicRefreshRate, 0};
    return time;
}

__attribute__((visibility("default")))
CVTime CVDisplayLinkGetOutputVideoLatency(CVDisplayLinkRef displayLink) {
    (void)displayLink;
    CVTime time = {0, kMosaicRefreshRate, 0};
    return time;
}

__attribute__((visibility("default")))
double CVDisplayLinkGetActualOutputVideoRefreshPeriod(CVDisplayLinkRef displayLink) {
    if (displayLink == NULL) return 0.0;
    pthread_mutex_lock(&displayLink->lock);
    Boolean running = displayLink->running;
    pthread_mutex_unlock(&displayLink->lock);
    return running ? (1.0 / kMosaicRefreshRate) : 0.0;
}

__attribute__((visibility("default")))
Boolean CVDisplayLinkIsRunning(CVDisplayLinkRef displayLink) {
    if (displayLink == NULL) return false;
    pthread_mutex_lock(&displayLink->lock);
    Boolean running = displayLink->running;
    pthread_mutex_unlock(&displayLink->lock);
    return running;
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkGetCurrentTime(CVDisplayLinkRef displayLink,
                                     CVTimeStamp* outTime) {
    if (displayLink == NULL || outTime == NULL) return kCVReturnInvalidArgument;
    pthread_mutex_lock(&displayLink->lock);
    *outTime = mosaicTimestamp(displayLink);
    pthread_mutex_unlock(&displayLink->lock);
    return kCVReturnSuccess;
}

__attribute__((visibility("default")))
CVReturn CVDisplayLinkTranslateTime(CVDisplayLinkRef displayLink,
                                    const CVTimeStamp* inTime,
                                    CVTimeStamp* outTime) {
    if (displayLink == NULL || inTime == NULL || outTime == NULL) {
        return kCVReturnInvalidArgument;
    }
    *outTime = *inTime;
    return kCVReturnSuccess;
}

__attribute__((visibility("default")))
CVDisplayLinkRef CVDisplayLinkRetain(CVDisplayLinkRef displayLink) {
    if (displayLink == NULL) return NULL;
    mosaicDisplayLinkRetainInternal(displayLink);
    return displayLink;
}

__attribute__((visibility("default")))
void CVDisplayLinkRelease(CVDisplayLinkRef displayLink) {
    mosaicDisplayLinkReleaseInternal(displayLink);
}
