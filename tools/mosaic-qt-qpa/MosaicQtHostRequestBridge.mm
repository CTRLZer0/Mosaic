/*
 * Mosaic — Qt QPA host request bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: C ABI consumed by MosaicInputContext and MosaicServices. Requests
 * cross the isolated runner boundary through generation-bound Darwin notifications
 * and the runner app-group; no Qt private types cross this transport.
 */
#import <Foundation/Foundation.h>

#include <notify.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

namespace {

constexpr NSUInteger kMaximumURLBytes = 16 * 1024;

NSString* SafeEnvironmentToken(const char* name) {
    const char* raw = getenv(name);
    if (raw == nullptr || raw[0] == '\0') return nil;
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

NSString* NotifyName(NSString* channel, NSString* key) {
    if (channel.length == 0 || key.length == 0) return nil;
    return [NSString stringWithFormat:@"dev.mosaic.qt.%@.%@", channel, key];
}

NSURL* ServiceDirectory(NSString** keyOut) {
    NSString* key = SafeEnvironmentToken("MOSAIC_GUEST_FRAME_KEY");
    NSString* group = SafeEnvironmentToken("MOSAIC_RUNNER_APP_GROUP");
    if (key.length == 0 || group.length == 0) return nil;
    NSURL* root = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:group];
    if (root == nil) return nil;
    NSURL* directory = [[root URLByAppendingPathComponent:@"MosaicRunner/qt-services"
                                               isDirectory:YES]
        URLByAppendingPathComponent:key isDirectory:YES];
    NSError* error = nil;
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:nil
                                                      error:&error]) return nil;
    if (keyOut != nullptr) *keyOut = key;
    return directory;
}

bool PostServiceRequest(NSDictionary* request, NSString* requestID) {
    NSString* key = nil;
    NSURL* directory = ServiceDirectory(&key);
    if (directory == nil || requestID.length == 0) return false;
    NSURL* destination = [[directory URLByAppendingPathComponent:requestID]
        URLByAppendingPathExtension:@"plist"];
    NSError* error = nil;
    if (![request writeToURL:destination error:&error]) return false;
    NSString* notification = NotifyName(@"service", key);
    if (notification.length == 0 || notify_post(notification.UTF8String) != NOTIFY_STATUS_OK) {
        [NSFileManager.defaultManager removeItemAtURL:destination error:nil];
        return false;
    }
    return true;
}

}  // namespace

extern "C" __attribute__((visibility("default")))
void MOSAICQtSetInputPanelVisible(int visible) {
    @autoreleasepool {
        NSString* key = SafeEnvironmentToken("MOSAIC_GUEST_FRAME_KEY");
        NSString* notification = NotifyName(visible != 0 ? @"input.show" : @"input.hide", key);
        if (notification.length > 0) (void)notify_post(notification.UTF8String);
    }
}

extern "C" __attribute__((visibility("default")))
int MOSAICQtOpenURL(const char* rawURL, int document) {
    @autoreleasepool {
        if (rawURL == nullptr || rawURL[0] == '\0') return 0;
        const size_t length = strnlen(rawURL, kMaximumURLBytes + 1);
        if (length == 0 || length > kMaximumURLBytes) return 0;
        NSString* encoded = [[NSString alloc] initWithBytes:rawURL
                                                    length:length
                                                  encoding:NSUTF8StringEncoding];
        NSURL* url = encoded.length > 0 ? [NSURL URLWithString:encoded] : nil;
        if (url == nil) return 0;

        NSString* requestID = NSUUID.UUID.UUIDString;
        NSDictionary* request = @{
            @"schema" : @1,
            @"kind" : document != 0 ? @"document" : @"url",
            @"url" : encoded,
            @"requestID" : requestID,
        };
        return PostServiceRequest(request, requestID) ? 1 : 0;
    }
}

extern "C" __attribute__((visibility("default")))
int MOSAICQtBeginFileDialog(const char* requestJSON,
                            char* requestIDBuffer,
                            size_t requestIDBufferSize) {
    @autoreleasepool {
        if (requestJSON == nullptr || requestIDBuffer == nullptr || requestIDBufferSize < 37) return 0;
        const size_t length = strnlen(requestJSON, 128 * 1024 + 1);
        if (length == 0 || length > 128 * 1024) return 0;
        NSData* data = [NSData dataWithBytes:requestJSON length:length];
        NSError* error = nil;
        id object = [NSJSONSerialization JSONObjectWithData:data options:0 error:&error];
        if (![object isKindOfClass:NSDictionary.class]) return 0;
        NSMutableDictionary* request = [(NSDictionary*)object mutableCopy];
        NSString* requestID = NSUUID.UUID.UUIDString;
        request[@"schema"] = @1;
        request[@"kind"] = @"file-dialog";
        request[@"requestID"] = requestID;
        if (!PostServiceRequest(request, requestID)) return 0;
        const char* utf8 = requestID.UTF8String;
        if (utf8 == nullptr || strlen(utf8) + 1 > requestIDBufferSize) return 0;
        strcpy(requestIDBuffer, utf8);
        return 1;
    }
}

extern "C" __attribute__((visibility("default")))
int MOSAICQtPollFileDialog(const char* rawRequestID,
                           char* responseBuffer,
                           size_t responseBufferSize) {
    @autoreleasepool {
        if (rawRequestID == nullptr || rawRequestID[0] == '\0' || responseBuffer == nullptr || responseBufferSize == 0)
            return -1;
        NSString* requestID = [NSString stringWithUTF8String:rawRequestID];
        if (requestID.length == 0 || requestID.length > 128) return -1;
        NSString* key = nil;
        NSURL* directory = ServiceDirectory(&key);
        (void)key;
        if (directory == nil) return -1;
        NSURL* responseURL = [[directory URLByAppendingPathComponent:requestID]
            URLByAppendingPathExtension:@"response.plist"];
        if (![NSFileManager.defaultManager fileExistsAtPath:responseURL.path]) return 0;
        NSDictionary* response = [NSDictionary dictionaryWithContentsOfURL:responseURL];
        if (![response isKindOfClass:NSDictionary.class]) {
            [NSFileManager.defaultManager removeItemAtURL:responseURL error:nil];
            return -1;
        }
        NSError* error = nil;
        NSData* data = [NSJSONSerialization dataWithJSONObject:response options:0 error:&error];
        if (data == nil || data.length + 1 > responseBufferSize) return -1;
        memcpy(responseBuffer, data.bytes, data.length);
        responseBuffer[data.length] = '\0';
        [NSFileManager.defaultManager removeItemAtURL:responseURL error:nil];
        return 1;
    }
}

extern "C" __attribute__((visibility("default")))
void MOSAICQtCancelFileDialog(const char* rawRequestID) {
    @autoreleasepool {
        if (rawRequestID == nullptr || rawRequestID[0] == '\0') return;
        NSString* target = [NSString stringWithUTF8String:rawRequestID];
        if (target.length == 0 || target.length > 128) return;
        NSString* requestID = NSUUID.UUID.UUIDString;
        NSDictionary* request = @{
            @"schema" : @1,
            @"kind" : @"file-dialog-cancel",
            @"requestID" : requestID,
            @"targetRequestID" : target,
        };
        (void)PostServiceRequest(request, requestID);
    }
}
