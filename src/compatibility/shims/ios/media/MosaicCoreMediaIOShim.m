/*
 * Mosaic — CoreMediaIO compatibility shim
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: iOS media SDK compatibility shim.
 * Changelog: 2026-08-27 — moved from the app-extension tree into the shared compatibility layer.
 */

#import <Foundation/Foundation.h>
#import <dispatch/dispatch.h>

#include <stdint.h>

//
// Shim CoreMediaIO per iOS: CoreMediaIO.framework (cattura video su macOS)
// non esiste su iOS — Chromium/Brave ci linkano forte e falliscono con
// "Symbol not found: _CMIOObjectGetPropertyData". L'host riscrive il load
// command su @rpath/MQ.framework/MQ (identità dyld DISTINTA, stesso pattern
// di MI/IOKit e MH/AudioUnit) e questo shim fornisce l'intera superficie
// pubblica CMIO come stub inerti: il guest si carica e la cattura video
// semplicemente non produce dispositivi.
//

// OSStatus è fornito da Foundation (SInt32).
typedef uint32_t CMIOObjectID;
typedef uint32_t CMIODeviceID;
typedef uint32_t CMIOStreamID;
typedef uint32_t CMIOObjectPropertySelector;
typedef uint32_t CMIOObjectPropertyScope;
typedef uint32_t CMIOObjectPropertyElement;

typedef struct {
    CMIOObjectPropertySelector mSelector;
    CMIOObjectPropertyScope mScope;
    CMIOObjectPropertyElement mElement;
} CMIOObjectPropertyAddress;

typedef void* CMIOStreamQueueRef;
typedef void* CMIOSampleBufferRef;
typedef void* CMSampleBufferRef;
typedef void* CMIOHardwareBeaconRef;

typedef void (*CMIODeviceStreamQueueAlteredProc)(CMIOStreamID streamID,
                                                 void* refCon);
typedef void (*CMIOObjectPropertyListenerProc)(CMIOObjectID objectID,
                                               uint32_t numberAddresses,
                                               const void* addresses);
typedef void (^CMIOObjectPropertyListenerBlock)(CMIOObjectPropertyAddress address,
                                                void* refCon);

#define MOSAIC_CMIO_STUB(ret, name, ...) \
    __attribute__((visibility("default"))) ret name(__VA_ARGS__) { return (ret)0; }
#define MOSAIC_CMIO_VOID_STUB(name, ...) \
    __attribute__((visibility("default"))) void name(__VA_ARGS__) { }

// CMIOHardware.h
MOSAIC_CMIO_STUB(OSStatus, CMIOHardwareLoad, CMIOHardwareBeaconRef)
MOSAIC_CMIO_STUB(OSStatus, CMIOHardwareUnload)
MOSAIC_CMIO_STUB(OSStatus, CMIOHardwareBeaconCreate,
                 CFAllocatorRef, CMIOHardwareBeaconRef*)

// CMIOHardwareObject.h
MOSAIC_CMIO_STUB(OSStatus, CMIOObjectHasProperty,
                 CMIOObjectID, const CMIOObjectPropertyAddress*, Boolean*)
MOSAIC_CMIO_STUB(OSStatus, CMIOObjectIsPropertySettable,
                 CMIOObjectID, const CMIOObjectPropertyAddress*, Boolean*)
MOSAIC_CMIO_STUB(OSStatus, CMIOObjectGetPropertyDataSize,
                 CMIOObjectID, const CMIOObjectPropertyAddress*,
                 uint32_t, const void*, uint32_t*)
MOSAIC_CMIO_STUB(OSStatus, CMIOObjectGetPropertyData,
                 CMIOObjectID, const CMIOObjectPropertyAddress*,
                 uint32_t, const void*, uint32_t, uint32_t*, void*)
MOSAIC_CMIO_STUB(OSStatus, CMIOObjectSetPropertyData,
                 CMIOObjectID, const CMIOObjectPropertyAddress*,
                 uint32_t, const void*, uint32_t, const void*)
MOSAIC_CMIO_STUB(OSStatus, CMIOObjectAddPropertyListener,
                 CMIOObjectID, const CMIOObjectPropertyAddress*,
                 CMIOObjectPropertyListenerProc, void*)
MOSAIC_CMIO_STUB(OSStatus, CMIOObjectRemovePropertyListener,
                 CMIOObjectID, const CMIOObjectPropertyAddress*,
                 CMIOObjectPropertyListenerProc, void*)
MOSAIC_CMIO_STUB(OSStatus, CMIOObjectAddPropertyListenerBlock,
                 CMIOObjectID, const CMIOObjectPropertyAddress*,
                 dispatch_queue_t, CMIOObjectPropertyListenerBlock)
MOSAIC_CMIO_STUB(OSStatus, CMIOObjectRemovePropertyListenerBlock,
                 CMIOObjectID, const CMIOObjectPropertyAddress*,
                 dispatch_queue_t, CMIOObjectPropertyListenerBlock)

// CMIOHardwareStream.h
MOSAIC_CMIO_STUB(OSStatus, CMIOStreamCopyBufferQueue,
                 CMIOStreamID, CMIODeviceStreamQueueAlteredProc,
                 void*, CMIOStreamQueueRef*)
MOSAIC_CMIO_STUB(OSStatus, CMIOStreamDeckCueNow, CMIOStreamID, uint32_t*)

// CMIOHardwareDevice.h
MOSAIC_CMIO_STUB(OSStatus, CMIODeviceStartStream, CMIODeviceID, CMIOStreamID)
MOSAIC_CMIO_STUB(OSStatus, CMIODeviceStopStream, CMIODeviceID, CMIOStreamID)
MOSAIC_CMIO_STUB(OSStatus, CMIODeviceProcessAVCCommand, CMIODeviceID, const void*)
MOSAIC_CMIO_STUB(OSStatus, CMIODeviceProcessCMIOCommand, CMIODeviceID, const void*)

// CMIOSampleBuffer.h
MOSAIC_CMIO_STUB(OSStatus, CMIOSampleBufferCreate,
                 CFAllocatorRef, CMIOStreamID, CMSampleBufferRef,
                 CMIOHardwareBeaconRef, CMIOSampleBufferRef*)
MOSAIC_CMIO_STUB(OSStatus, CMIOSampleBufferGetSampleBuffer,
                 CMIOSampleBufferRef, CMSampleBufferRef*)
MOSAIC_CMIO_STUB(uint32_t, CMIOSampleBufferGetSequenceNumber, CMIOSampleBufferRef)
