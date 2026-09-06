/*
 * Mosaic — unified cross-process clipboard transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicClipboardTransport.h"

#import <notify.h>
#import <objc/message.h>

NSString* const MOSAICClipboardTransportAppGroupIdentifier = @"group.dev.mosaic.vfs";
const char* const MOSAICClipboardTransportDarwinNotification = "dev.mosaic.clipboard.changed";

static constexpr NSUInteger kMosaicClipboardMaximumUTF8Bytes = 4 * 1024 * 1024;

static NSURL* MosaicClipboardContainerURL(void) {
    NSFileManager* manager = NSFileManager.defaultManager;
    SEL selector = NSSelectorFromString(@"containerURLForSecurityApplicationGroupIdentifier:");
    if (![manager respondsToSelector:selector]) return nil;
    return ((id (*)(id, SEL, id))objc_msgSend)(manager, selector,
        MOSAICClipboardTransportAppGroupIdentifier);
}

static NSURL* MosaicClipboardStateURL(BOOL createDirectory) {
    NSURL* root = MosaicClipboardContainerURL();
    if (root == nil) return nil;
    NSURL* directory = [[root URLByAppendingPathComponent:@"Mosaic" isDirectory:YES]
        URLByAppendingPathComponent:@"Clipboard" isDirectory:YES];
    if (createDirectory) {
        NSError* error = nil;
        if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                     withIntermediateDirectories:YES
                                                      attributes:nil error:&error]) {
            NSLog(@"[MosaicClipboard] unable to create shared directory: %@", error);
            return nil;
        }
    }
    return [directory URLByAppendingPathComponent:@"current.plist" isDirectory:NO];
}

NSDictionary* MOSAICClipboardTransportReadState(void) {
    NSURL* url = MosaicClipboardStateURL(NO);
    if (url == nil) return nil;
    NSDictionary* value = [NSDictionary dictionaryWithContentsOfURL:url];
    if (![value isKindOfClass:NSDictionary.class] || [value[@"schema"] integerValue] != 1) return nil;
    return value;
}

NSString* MOSAICClipboardTransportReadString(void) {
    id value = MOSAICClipboardTransportReadState()[@"text"];
    return [value isKindOfClass:NSString.class] ? value : nil;
}

BOOL MOSAICClipboardTransportWriteString(NSString* text, NSString* source) {
    if (![text isKindOfClass:NSString.class]) return NO;
    NSData* utf8 = [text dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    if (utf8 == nil || utf8.length > kMosaicClipboardMaximumUTF8Bytes) return NO;
    NSURL* url = MosaicClipboardStateURL(YES);
    if (url == nil) return NO;

    NSDictionary* state = @{
        @"schema": @1,
        @"token": NSUUID.UUID.UUIDString,
        @"timestamp": @([NSDate.date timeIntervalSince1970]),
        @"source": source.length > 0 ? source : @"unknown",
        @"text": text,
    };
    NSError* error = nil;
    NSData* encoded = [NSPropertyListSerialization dataWithPropertyList:state
                                                                  format:NSPropertyListBinaryFormat_v1_0
                                                                 options:0 error:&error];
    if (encoded == nil || ![encoded writeToURL:url options:NSDataWritingAtomic error:&error]) {
        NSLog(@"[MosaicClipboard] unable to publish shared clipboard: %@", error);
        return NO;
    }
    notify_post(MOSAICClipboardTransportDarwinNotification);
    return YES;
}
