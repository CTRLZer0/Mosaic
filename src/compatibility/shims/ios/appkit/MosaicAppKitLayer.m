/*
 * Mosaic — AppKit layer presentation surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: captures guest Core Animation backing-store images for UIKit presentation.
 * Changelog:
 * - 2026-08-28 — add a raster fallback for Qt Cocoa layer-backed windows.
 */

#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <QuartzCore/QuartzCore.h>

#import "MosaicAppKitCompatPrivate.h"

#include <objc/runtime.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static NSHashTable<CALayer*>* MosaicGuestLayers;
static NSObject* MosaicGuestLayersLock;
static atomic_int MosaicLayerEncodeBusy;
static BOOL MosaicLayerCaptureLogged;
static BOOL MosaicLayerImageLogged;
static BOOL MosaicLayerNoImageLogged;

static void MosaicInitializeLayerRegistry(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        MosaicGuestLayersLock = [NSObject new];
        MosaicGuestLayers = [NSHashTable weakObjectsHashTable];
    });
}

void MosaicTrackGuestLayer(CALayer* layer) {
    if (layer == nil) {
        return;
    }
    MosaicInitializeLayerRegistry();
    @synchronized (MosaicGuestLayersLock) {
        [MosaicGuestLayers addObject:layer];
    }
    if (!MosaicLayerCaptureLogged) {
        MosaicLayerCaptureLogged = YES;
        fprintf(stderr, "[MosaicLayer] guest layer registered: %s\n",
                NSStringFromClass(layer.class).UTF8String);
        fflush(stderr);
    }
}

BOOL MosaicIsGuestLayer(CALayer* layer) {
    if (layer == nil) {
        return NO;
    }
    MosaicInitializeLayerRegistry();
    @synchronized (MosaicGuestLayersLock) {
        return [MosaicGuestLayers containsObject:layer];
    }
}

static NSString* MosaicLayerKey(void) {
    const char* rawKey = getenv("MOSAIC_GUEST_FRAME_KEY");
    NSString* key = [NSString stringWithUTF8String:rawKey ?: ""];
    return key.length > 0 ? key : [NSString stringWithFormat:@"pid-%d", getpid()];
}

static NSString* MosaicLayerFramePath(void) {
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:@"group.dev.mosaic.shared"];
    if (groupURL == nil) {
        return [NSTemporaryDirectory() stringByAppendingPathComponent:
            [NSString stringWithFormat:@"mosaic-%@-layer.png", MosaicLayerKey()]];
    }
    NSURL* directory = [groupURL URLByAppendingPathComponent:
        @"MosaicRunner/frames" isDirectory:YES];
    [NSFileManager.defaultManager createDirectoryAtURL:directory
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:nil];
    return [directory.path stringByAppendingPathComponent:
        [NSString stringWithFormat:@"%@-layer.png", MosaicLayerKey()]];
}

static void MosaicPublishLayerImage(CGImageRef image) {
    if (image == NULL ||
        !atomic_compare_exchange_strong(&MosaicLayerEncodeBusy, &(int){0}, 1)) {
        return;
    }
    CGImageRef retainedImage = CGImageCreateCopy(image);
    if (retainedImage == NULL) {
        atomic_store(&MosaicLayerEncodeBusy, 0);
        return;
    }
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        NSMutableData* png = [NSMutableData data];
        CGImageDestinationRef destination = CGImageDestinationCreateWithData(
            (__bridge CFMutableDataRef)png, CFSTR("public.png"), 1, NULL);
        BOOL encoded = NO;
        if (destination != NULL) {
            CGImageDestinationAddImage(destination, retainedImage, NULL);
            encoded = CGImageDestinationFinalize(destination);
            CFRelease(destination);
        }
        if (encoded) {
            NSString* path = MosaicLayerFramePath();
            if ([png writeToFile:path atomically:YES]) {
                if (!MosaicLayerImageLogged) {
                    MosaicLayerImageLogged = YES;
                    fprintf(stderr, "[MosaicLayer] backing-store frame published: %s (%lux%lu)\n",
                            path.fileSystemRepresentation,
                            (unsigned long)CGImageGetWidth(retainedImage),
                            (unsigned long)CGImageGetHeight(retainedImage));
                    fflush(stderr);
                }
                fprintf(stdout, "__MOSAIC_FRAME__%s\n", path.fileSystemRepresentation);
                fflush(stdout);
            }
        }
        CGImageRelease(retainedImage);
        atomic_store(&MosaicLayerEncodeBusy, 0);
    });
}

typedef void (*MosaicLayerSetContentsFunction)(id, SEL, id);
static MosaicLayerSetContentsFunction MosaicOriginalSetContents;

static void MosaicSetContents(id layer, SEL selector, id contents) {
    MosaicOriginalSetContents(layer, selector, contents);
    if (!MosaicIsGuestLayer((CALayer*)layer) || contents == nil) {
        return;
    }
    CFTypeRef value = (__bridge CFTypeRef)contents;
    if (value != NULL && CFGetTypeID(value) == CGImageGetTypeID()) {
        MosaicPublishLayerImage((CGImageRef)value);
        return;
    }
    if (!MosaicLayerNoImageLogged) {
        MosaicLayerNoImageLogged = YES;
        fprintf(stderr, "[MosaicLayer] guest layer contents are not a CGImage (%s)\n",
                NSStringFromClass([contents class]).UTF8String);
        fflush(stderr);
    }
}

typedef void (*MosaicLayerAddSublayerFunction)(id, SEL, CALayer*);
static MosaicLayerAddSublayerFunction MosaicOriginalAddSublayer;

static void MosaicAddSublayer(id layer, SEL selector, CALayer* child) {
    MosaicOriginalAddSublayer(layer, selector, child);
    if (MosaicIsGuestLayer((CALayer*)layer)) {
        MosaicTrackGuestLayer(child);
    }
}

static void MosaicInstallLayerCapture(void) {
    MosaicInitializeLayerRegistry();
    Method contentsMethod = class_getInstanceMethod(CALayer.class, @selector(setContents:));
    Method sublayerMethod = class_getInstanceMethod(CALayer.class, @selector(addSublayer:));
    if (contentsMethod != NULL) {
        MosaicOriginalSetContents = (MosaicLayerSetContentsFunction)
            method_getImplementation(contentsMethod);
        method_setImplementation(contentsMethod, (IMP)MosaicSetContents);
    }
    if (sublayerMethod != NULL) {
        MosaicOriginalAddSublayer = (MosaicLayerAddSublayerFunction)
            method_getImplementation(sublayerMethod);
        method_setImplementation(sublayerMethod, (IMP)MosaicAddSublayer);
    }
}

__attribute__((constructor))
static void MosaicAppKitLayerInitialize(void) {
    MosaicInstallLayerCapture();
}
