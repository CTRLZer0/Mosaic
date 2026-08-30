/*
 * Mosaic — Qt runtime host bridge
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: tiny guest-side ABI used by MosaicQtQPA for services that must cross
 * the runner process boundary. Transport is generation-bound by the runner
 * request key and app-group; no Qt or AppKit types cross this ABI.
 */
#import <Foundation/Foundation.h>

#include <notify.h>
#include <stdlib.h>
#include <string.h>

static const NSUInteger kMosaicQtMaximumURLBytes = 16 * 1024;

static NSString* MosaicQtSafeEnvironmentToken(const char* name) {
    const char* raw = getenv(name);
    if (raw == NULL || raw[0] == '\0') return nil;
    NSString* value = [NSString stringWithUTF8String:raw];
    if (value.length == 0 || value.length > 512) return nil;
    static NSCharacterSet* allowed;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        allowed = [NSCharacterSet characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    });
    return [value rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound
        ? value : nil;
}

static NSString* MosaicQtNotifyName(NSString* channel, NSString* key) {
    if (channel.length == 0 || key.length == 0) return nil;
    return [NSString stringWithFormat:@"dev.mosaic.qt.%@.%@", channel, key];
}

void MOSAICQtSetInputPanelVisible(int visible) {
    @autoreleasepool {
        NSString* key = MosaicQtSafeEnvironmentToken("MOSAIC_GUEST_FRAME_KEY");
        NSString* channel = visible != 0 ? @"input.show" : @"input.hide";
        NSString* notification = MosaicQtNotifyName(channel, key);
        if (notification.length > 0) (void)notify_post(notification.UTF8String);
    }
}

int MOSAICQtOpenURL(const char* rawURL, int document) {
    @autoreleasepool {
        if (rawURL == NULL || rawURL[0] == '\0') return 0;
        const size_t length = strnlen(rawURL, kMosaicQtMaximumURLBytes + 1);
        if (length == 0 || length > kMosaicQtMaximumURLBytes) return 0;
        NSString* encoded = [[NSString alloc] initWithBytes:rawURL
                                                    length:length
                                                  encoding:NSUTF8StringEncoding];
        NSURL* url = encoded.length > 0 ? [NSURL URLWithString:encoded] : nil;
        if (url == nil) return 0;

        NSString* key = MosaicQtSafeEnvironmentToken("MOSAIC_GUEST_FRAME_KEY");
        NSString* group = MosaicQtSafeEnvironmentToken("MOSAIC_RUNNER_APP_GROUP");
        if (key.length == 0 || group.length == 0) return 0;
        NSURL* root = [NSFileManager.defaultManager
            containerURLForSecurityApplicationGroupIdentifier:group];
        if (root == nil) return 0;

        NSURL* directory = [[root URLByAppendingPathComponent:@"MosaicRunner/qt-services"
                                                   isDirectory:YES]
            URLByAppendingPathComponent:key isDirectory:YES];
        NSError* error = nil;
        if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                    withIntermediateDirectories:YES
                                                     attributes:nil
                                                          error:&error]) return 0;

        NSString* requestID = NSUUID.UUID.UUIDString;
        NSURL* destination = [[directory URLByAppendingPathComponent:requestID]
            URLByAppendingPathExtension:@"plist"];
        NSDictionary* request = @{
            @"schema" : @1,
            @"kind" : document != 0 ? @"document" : @"url",
            @"url" : encoded,
            @"requestID" : requestID,
        };
        if (![request writeToURL:destination error:&error]) return 0;

        NSString* notification = MosaicQtNotifyName(@"service", key);
        if (notification.length == 0 || notify_post(notification.UTF8String) != NOTIFY_STATUS_OK) {
            [NSFileManager.defaultManager removeItemAtURL:destination error:nil];
            return 0;
        }
        return 1;
    }
}
