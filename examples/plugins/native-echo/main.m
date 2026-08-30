/*
 * Mosaic — reference native macOS plugin.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Build the executable with Foundation, then place it at:
 *   NativeEcho.bundle/Contents/MacOS/MosaicNativeEcho
 * and copy mosaic-plugin.json to:
 *   NativeEcho.bundle/Contents/Resources/mosaic-plugin.json
 */
#import <Foundation/Foundation.h>

#include <arpa/inet.h>
#include <stdio.h>

static const uint32_t kMaxRequestBytes = 1024 * 1024;
static const uint32_t kMaxResponseBytes = 8 * 1024 * 1024;

static BOOL ReadExact(FILE* stream, void* output, size_t size) {
    uint8_t* cursor = output;
    while (size > 0) {
        const size_t count = fread(cursor, 1, size, stream);
        if (count == 0) return NO;
        cursor += count;
        size -= count;
    }
    return YES;
}

static NSDictionary* ReadRequest(NSError** error) {
    uint32_t encodedLength = 0;
    if (!ReadExact(stdin, &encodedLength, sizeof(encodedLength))) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:@"dev.mosaic.example.native-echo"
                                         code:1
                                     userInfo:@{NSLocalizedDescriptionKey : @"Missing request frame."}];
        }
        return nil;
    }
    const uint32_t length = ntohl(encodedLength);
    if (length == 0 || length > kMaxRequestBytes) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:@"dev.mosaic.example.native-echo"
                                         code:2
                                     userInfo:@{NSLocalizedDescriptionKey : @"Request exceeds protocol bounds."}];
        }
        return nil;
    }

    NSMutableData* data = [NSMutableData dataWithLength:length];
    if (!ReadExact(stdin, data.mutableBytes, length)) return nil;
    id json = [NSJSONSerialization JSONObjectWithData:data options:0 error:error];
    return [json isKindOfClass:NSDictionary.class] ? json : nil;
}

static BOOL WriteResponse(NSDictionary* response, NSError** error) {
    NSData* data = [NSJSONSerialization dataWithJSONObject:response options:0 error:error];
    if (data.length == 0 || data.length > kMaxResponseBytes) return NO;
    uint32_t encodedLength = htonl((uint32_t)data.length);
    if (fwrite(&encodedLength, 1, sizeof(encodedLength), stdout) != sizeof(encodedLength)) return NO;
    if (fwrite(data.bytes, 1, data.length, stdout) != data.length) return NO;
    return fflush(stdout) == 0;
}

int main(void) {
    @autoreleasepool {
        NSError* error = nil;
        NSDictionary* request = ReadRequest(&error);
        if (request == nil) {
            fprintf(stderr, "native-echo: %s\n",
                    error.localizedDescription.UTF8String ?: "invalid request");
            return 1;
        }

        NSNumber* protocol = [request[@"protocolVersion"] isKindOfClass:NSNumber.class]
            ? request[@"protocolVersion"] : nil;
        NSString* requestID = [request[@"requestID"] isKindOfClass:NSString.class]
            ? request[@"requestID"] : nil;
        NSString* method = [request[@"method"] isKindOfClass:NSString.class]
            ? request[@"method"] : nil;
        if (protocol.unsignedIntegerValue != 1 || requestID.length == 0) {
            fprintf(stderr, "native-echo: unsupported or malformed request\n");
            return 1;
        }

        BOOL succeeded = [method isEqualToString:@"command.execute"];
        NSMutableDictionary* response = [@{
            @"protocolVersion" : @1,
            @"requestID" : requestID,
            @"succeeded" : @(succeeded),
            @"message" : succeeded
                ? @"Native macOS plugin protocol is working."
                : @"This example implements only command.execute.",
            // Swift's JSONEncoder serializes Data as Base64; use the same
            // representation for an empty response payload.
            @"payload" : @"",
        } mutableCopy];
        if (!succeeded) response[@"errorCode"] = @"method-not-found";

        if (!WriteResponse(response, &error)) {
            fprintf(stderr, "native-echo: %s\n",
                    error.localizedDescription.UTF8String ?: "response write failed");
            return 1;
        }
        return 0;
    }
}
