/*
 * Mosaic — ApplicationServices compatibility surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * The private AX client classifier is imported by Xcode 27's
 * DVTUserInterfaceKit. Its call site takes no arguments and consumes w0.
 * A native macOS process outside an accessibility request returns 0; iOS has
 * no corresponding desktop requesting-client context, so preserve that
 * baseline classification.
 */

#include <stdint.h>

__attribute__((visibility("default")))
uint32_t _AXGetClientForCurrentRequestUntrusted(void) {
    return 0;
}


/*
 * Private CoreDrag compatibility used by IDEKit.  ARM64 call-site analysis in
 * Xcode 27 establishes GetCurrentDrag(void) -> pointer and
 * ChangeBehaviors(pointer, uint32_t, uint32_t) -> 32-bit status.  A macOS host
 * probe outside an active drag returns NULL and ChangeBehaviors(NULL, 0, 0)
 * returns -1850.  Mosaic currently has no desktop CoreDrag session, so preserve
 * that fail-closed baseline instead of manufacturing a drag object.
 */
typedef void* MosaicCoreDragRef;

__attribute__((used, visibility("default")))
MosaicCoreDragRef CoreDragGetCurrentDrag(void) {
    return 0;
}

__attribute__((used, visibility("default")))
int32_t CoreDragChangeBehaviors(MosaicCoreDragRef drag, uint32_t setBehaviors,
                                uint32_t clearBehaviors) {
    (void)drag;
    (void)setBehaviors;
    (void)clearBehaviors;
    return -1850;
}

/* Desktop ApplicationServices fallbacks formerly inherited through MC. */
#include <CoreFoundation/CoreFoundation.h>
#include <stddef.h>

typedef struct MosaicIconRefOpaque* MosaicIconRef;

__attribute__((used, visibility("default")))
Boolean AXIsProcessTrustedWithOptions(CFDictionaryRef options) {
    (void)options;
    return 0;
}

__attribute__((used, visibility("default")))
CFStringRef kAXTrustedCheckOptionPrompt = CFSTR("AXTrustedCheckOptionPrompt");

__attribute__((used, visibility("default")))
int32_t GetIconRef(int16_t volumeReference, uint32_t creator, uint32_t iconType,
                   MosaicIconRef* iconRef) {
    (void)volumeReference; (void)creator; (void)iconType;
    if (iconRef != NULL) *iconRef = NULL;
    return -43;
}

__attribute__((used, visibility("default")))
int32_t ReleaseIconRef(MosaicIconRef iconRef) {
    (void)iconRef;
    return 0;
}

#define MOSAIC_APPLICATION_SERVICES_STUB(name) \
    __attribute__((visibility("default"))) uintptr_t name(void) { return 0; }

MOSAIC_APPLICATION_SERVICES_STUB(AXObserverAddNotification)
MOSAIC_APPLICATION_SERVICES_STUB(AXObserverCreateWithInfoCallback)
MOSAIC_APPLICATION_SERVICES_STUB(AXObserverGetRunLoopSource)
MOSAIC_APPLICATION_SERVICES_STUB(AXTextMarkerCreate)
MOSAIC_APPLICATION_SERVICES_STUB(AXTextMarkerGetBytePtr)
MOSAIC_APPLICATION_SERVICES_STUB(AXTextMarkerGetLength)
MOSAIC_APPLICATION_SERVICES_STUB(AXTextMarkerGetTypeID)
MOSAIC_APPLICATION_SERVICES_STUB(AXTextMarkerRangeCopyEndMarker)
MOSAIC_APPLICATION_SERVICES_STUB(AXTextMarkerRangeCopyStartMarker)
MOSAIC_APPLICATION_SERVICES_STUB(AXTextMarkerRangeCreate)
MOSAIC_APPLICATION_SERVICES_STUB(AXTextMarkerRangeGetTypeID)
MOSAIC_APPLICATION_SERVICES_STUB(AXUIElementCopyActionNames)
MOSAIC_APPLICATION_SERVICES_STUB(AXUIElementCopyAttributeNames)
MOSAIC_APPLICATION_SERVICES_STUB(AXUIElementCopyAttributeValue)
MOSAIC_APPLICATION_SERVICES_STUB(AXUIElementCopyParameterizedAttributeNames)
MOSAIC_APPLICATION_SERVICES_STUB(AXUIElementCopyParameterizedAttributeValue)
MOSAIC_APPLICATION_SERVICES_STUB(AXUIElementCreateApplication)
MOSAIC_APPLICATION_SERVICES_STUB(AXUIElementGetTypeID)
MOSAIC_APPLICATION_SERVICES_STUB(AXUIElementPerformAction)
MOSAIC_APPLICATION_SERVICES_STUB(AXUIElementSetAttributeValue)
MOSAIC_APPLICATION_SERVICES_STUB(AXValueCreate)
MOSAIC_APPLICATION_SERVICES_STUB(AXValueGetType)
MOSAIC_APPLICATION_SERVICES_STUB(AXValueGetTypeID)
MOSAIC_APPLICATION_SERVICES_STUB(AXValueGetValue)
MOSAIC_APPLICATION_SERVICES_STUB(GetProcessInformation)
MOSAIC_APPLICATION_SERVICES_STUB(PMCopyPageFormat)
MOSAIC_APPLICATION_SERVICES_STUB(PMCopyPrintSettings)
MOSAIC_APPLICATION_SERVICES_STUB(PMCreatePageFormatWithPMPaper)
MOSAIC_APPLICATION_SERVICES_STUB(PMGetAdjustedPageRect)
MOSAIC_APPLICATION_SERVICES_STUB(PMGetAdjustedPaperRect)
MOSAIC_APPLICATION_SERVICES_STUB(PMGetOrientation)
MOSAIC_APPLICATION_SERVICES_STUB(PMGetPageFormatPaper)
MOSAIC_APPLICATION_SERVICES_STUB(PMPageFormatCreateDataRepresentation)
MOSAIC_APPLICATION_SERVICES_STUB(PMPageFormatCreateWithDataRepresentation)
MOSAIC_APPLICATION_SERVICES_STUB(PMPaperCreateCustom)
MOSAIC_APPLICATION_SERVICES_STUB(PMPaperGetHeight)
MOSAIC_APPLICATION_SERVICES_STUB(PMPaperGetMargins)
MOSAIC_APPLICATION_SERVICES_STUB(PMPaperGetPPDPaperName)
MOSAIC_APPLICATION_SERVICES_STUB(PMPaperGetWidth)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrintSettingsCreateDataRepresentation)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrintSettingsCreateWithDataRepresentation)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrintSettingsSetJobName)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrintSettingsSetValue)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrinterCreateFromPrinterID)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrinterGetID)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrinterGetIndexedPrinterResolution)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrinterGetPaperList)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrinterGetPrinterResolutionCount)
MOSAIC_APPLICATION_SERVICES_STUB(PMPrinterSetOutputResolution)
MOSAIC_APPLICATION_SERVICES_STUB(PMRelease)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionBeginCGDocumentNoDialog)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionBeginPageNoDialog)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionCopyDestinationFormat)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionCopyDestinationLocation)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionEndDocumentNoDialog)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionEndPageNoDialog)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionGetCGGraphicsContext)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionGetCurrentPrinter)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionGetDestinationType)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionSetCurrentPMPrinter)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionSetDestination)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionValidtePageFormat)
MOSAIC_APPLICATION_SERVICES_STUB(PMSessionValidtePrintSettings)
MOSAIC_APPLICATION_SERVICES_STUB(PMSetCollate)
MOSAIC_APPLICATION_SERVICES_STUB(PMSetCopies)
MOSAIC_APPLICATION_SERVICES_STUB(PMSetDuplex)
MOSAIC_APPLICATION_SERVICES_STUB(PMSetOrientation)
MOSAIC_APPLICATION_SERVICES_STUB(SetApplicationIsDaemon)
MOSAIC_APPLICATION_SERVICES_STUB(TransformProcessType)
MOSAIC_APPLICATION_SERVICES_STUB(UAZoomChangeFocus)
MOSAIC_APPLICATION_SERVICES_STUB(UAZoomEnabled)
