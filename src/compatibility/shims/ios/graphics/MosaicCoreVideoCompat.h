/*
 * Mosaic — CoreVideo display-link compatibility contract
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: macOS CVDisplayLink ABI declarations for the iOS shim.
 * Changelog:
 * - 2026-08-27 — define the public display-link subset absent from iOS.
 */

#ifndef MOSAIC_CORE_VIDEO_COMPAT_H
#define MOSAIC_CORE_VIDEO_COMPAT_H

#include <CoreVideo/CVBase.h>
#include <CoreVideo/CVReturn.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t CGDirectDisplayID;
typedef uint32_t CGOpenGLDisplayMask;
typedef struct MosaicCVDisplayLink MosaicCVDisplayLink;
typedef MosaicCVDisplayLink* CVDisplayLinkRef;

typedef CVReturn (*MosaicCVDisplayLinkOutputCallback)(
    CVDisplayLinkRef displayLink,
    const CVTimeStamp* inNow,
    const CVTimeStamp* inOutputTime,
    CVOptionFlags flagsIn,
    CVOptionFlags* flagsOut,
    void* displayLinkContext);

typedef CVReturn (^MosaicCVDisplayLinkOutputHandler)(
    CVDisplayLinkRef displayLink,
    const CVTimeStamp* inNow,
    const CVTimeStamp* inOutputTime,
    CVOptionFlags flagsIn,
    CVOptionFlags* flagsOut);

CFTypeID CVDisplayLinkGetTypeID(void);
CVReturn CVDisplayLinkCreateWithCGDisplays(CGDirectDisplayID* displayArray,
                                           CFIndex count,
                                           CVDisplayLinkRef* displayLinkOut);
CVReturn CVDisplayLinkCreateWithOpenGLDisplayMask(CGOpenGLDisplayMask mask,
                                                  CVDisplayLinkRef* displayLinkOut);
CVReturn CVDisplayLinkCreateWithCGDisplay(CGDirectDisplayID displayID,
                                          CVDisplayLinkRef* displayLinkOut);
CVReturn CVDisplayLinkCreateWithActiveCGDisplays(CVDisplayLinkRef* displayLinkOut);
CVReturn CVDisplayLinkSetCurrentCGDisplay(CVDisplayLinkRef displayLink,
                                          CGDirectDisplayID displayID);
CVReturn CVDisplayLinkSetCurrentCGDisplayFromOpenGLContext(
    CVDisplayLinkRef displayLink, void* context, void* pixelFormat);
CGDirectDisplayID CVDisplayLinkGetCurrentCGDisplay(CVDisplayLinkRef displayLink);
CVReturn CVDisplayLinkSetOutputCallback(CVDisplayLinkRef displayLink,
                                         MosaicCVDisplayLinkOutputCallback callback,
                                         void* userInfo);
CVReturn CVDisplayLinkSetOutputHandler(CVDisplayLinkRef displayLink,
                                       MosaicCVDisplayLinkOutputHandler handler);
CVReturn CVDisplayLinkStart(CVDisplayLinkRef displayLink);
CVReturn CVDisplayLinkStop(CVDisplayLinkRef displayLink);
CVTime CVDisplayLinkGetNominalOutputVideoRefreshPeriod(CVDisplayLinkRef displayLink);
CVTime CVDisplayLinkGetOutputVideoLatency(CVDisplayLinkRef displayLink);
double CVDisplayLinkGetActualOutputVideoRefreshPeriod(CVDisplayLinkRef displayLink);
Boolean CVDisplayLinkIsRunning(CVDisplayLinkRef displayLink);
CVReturn CVDisplayLinkGetCurrentTime(CVDisplayLinkRef displayLink,
                                     CVTimeStamp* outTime);
CVReturn CVDisplayLinkTranslateTime(CVDisplayLinkRef displayLink,
                                    const CVTimeStamp* inTime,
                                    CVTimeStamp* outTime);
CVDisplayLinkRef CVDisplayLinkRetain(CVDisplayLinkRef displayLink);
void CVDisplayLinkRelease(CVDisplayLinkRef displayLink);

#ifdef __cplusplus
}
#endif

#endif
