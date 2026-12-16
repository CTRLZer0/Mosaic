// SPDX-License-Identifier: AGPL-3.0-only
#import <Foundation/Foundation.h>
#import <assert.h>

#import "MosaicLibraryInstall.h"

static NSURL* Payload(NSURL* bundle) {
    return [bundle URLByAppendingPathComponent:@"payload"];
}

static void MakeBundle(NSURL* bundle, NSString* version) {
    assert([NSFileManager.defaultManager createDirectoryAtURL:bundle
                                   withIntermediateDirectories:NO attributes:nil error:nil]);
    assert([version writeToURL:Payload(bundle) atomically:YES encoding:NSUTF8StringEncoding error:nil]);
}

static NSString* ReadText(NSURL* url) {
    return [NSString stringWithContentsOfURL:url encoding:NSUTF8StringEncoding error:nil];
}

int main(void) {
    @autoreleasepool {
        NSFileManager* files = NSFileManager.defaultManager;
        NSURL* root = [NSURL fileURLWithPath:[NSTemporaryDirectory()
            stringByAppendingPathComponent:NSUUID.UUID.UUIDString] isDirectory:YES];
        assert([files createDirectoryAtURL:root withIntermediateDirectories:NO attributes:nil error:nil]);
        NSURL* installed = [root URLByAppendingPathComponent:@"Guest.app" isDirectory:YES];
        NSURL* staged = [root URLByAppendingPathComponent:@"staged" isDirectory:YES];
        NSURL* index = [root URLByAppendingPathComponent:@".library.json"];

        @try {
            NSError* error = nil;
            BOOL (^writeIndex)(NSError**) = ^BOOL(NSError** writeError) {
                assert([ReadText(Payload(installed)) isEqualToString:@"one"]);
                NSData* entry = [@"[{\"relativePath\":\"Guest.app\"}]" dataUsingEncoding:NSUTF8StringEncoding];
                return [entry writeToURL:index options:NSDataWritingAtomic error:writeError];
            };
            MakeBundle(staged, @"one");
            assert(MOSAICInstallLibraryBundle(staged, installed, writeIndex, &error));
            assert(error == nil);
            NSArray* saved = [NSJSONSerialization JSONObjectWithData:[NSData dataWithContentsOfURL:index]
                                                            options:0 error:nil];
            assert([saved.firstObject[@"relativePath"] isEqualToString:@"Guest.app"]);

            // A failed index write during replacement must restore the previous payload.
            MakeBundle(staged, @"two");
            assert(!MOSAICInstallLibraryBundle(staged, installed, ^BOOL(NSError** writeError) {
                assert([ReadText(Payload(installed)) isEqualToString:@"two"]);
                *writeError = [NSError errorWithDomain:NSCocoaErrorDomain
                                                code:NSFileWriteNoPermissionError userInfo:nil];
                return NO;
            }, &error));
            assert(error.code == NSFileWriteNoPermissionError);
            assert([ReadText(Payload(installed)) isEqualToString:@"one"]);
            assert([ReadText(index) isEqualToString:@"[{\"relativePath\":\"Guest.app\"}]"]);

            // Staging failure must leave the prior bundle and index in place.
            assert(!MOSAICInstallLibraryBundle(staged, installed, writeIndex, &error));
            assert([ReadText(Payload(installed)) isEqualToString:@"one"]);

            // A new bundle must not survive a rejected index write as an unregistered app.
            NSURL* other = [root URLByAppendingPathComponent:@"Other.app" isDirectory:YES];
            MakeBundle(staged, @"three");
            assert(!MOSAICInstallLibraryBundle(staged, other, ^BOOL(__unused NSError** writeError) {
                return NO;
            }, nil));
            assert(![files fileExistsAtPath:other.path]);
        } @finally {
            [files removeItemAtURL:root error:nil];
        }
    }
    return 0;
}
