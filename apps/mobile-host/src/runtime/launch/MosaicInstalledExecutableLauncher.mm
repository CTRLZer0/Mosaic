/*
 * Mosaic — VFS-installed Darwin CLI launcher.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Wraps a thin arm64 Mach-O command in the reusable CLI trampoline,
 *         then executes it inside a generation-bound Mosaic AOT runner.
 */
#import "MosaicInstalledExecutableLauncher.h"

#import <Foundation/Foundation.h>
#import <CommonCrypto/CommonDigest.h>
#import <mach-o/loader.h>

#import "MosaicLaunch.h"
#import "MosaicLocalization.h"
#import "MosaicMachO.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <mosaic/process/ExecutableLauncher.h>

namespace {
using mosaic::process::CommandEnvironment;
using mosaic::process::CommandResult;
using mosaic::process::ExecutableLauncher;

static constexpr NSTimeInterval kCLICompletionTimeout = 10.0 * 60.0;
static NSString* const kCLIBundleVersion = @"2";

CommandResult Failure(int code, NSString* message) {
    CommandResult result;
    result.exitCode = code;
    result.stderrText = std::string("mosaic-cli: ") + (message.UTF8String ?: "launch failed") + "\n";
    return result;
}

NSString* SHA256Hex(NSData* data) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH] = {};
    CC_SHA256(data.bytes, (CC_LONG)data.length, digest);
    NSMutableString* value = [NSMutableString stringWithCapacity:CC_SHA256_DIGEST_LENGTH * 2];
    for (unsigned char byte : digest) [value appendFormat:@"%02x", byte];
    return value;
}

NSString* GuestPath(const std::filesystem::path& root, const std::filesystem::path& host) {
    const auto relative = host.lexically_relative(root);
    if (relative.empty() || relative == ".") return @"/";
    std::string value = "/" + relative.generic_string();
    return [NSString stringWithUTF8String:value.c_str()] ?: @"/";
}

NSDictionary<NSString*, NSString*>* EnvironmentDictionary(const CommandEnvironment& environment) {
    NSMutableDictionary<NSString*, NSString*>* values = [NSMutableDictionary dictionary];
    for (const auto& [key, value] : environment.variables) {
        if (values.count >= 256) break;
        NSString* nativeKey = [NSString stringWithUTF8String:key.c_str()];
        NSString* nativeValue = [NSString stringWithUTF8String:value.c_str()];
        if (nativeKey.length != 0 && nativeValue != nil) values[nativeKey] = nativeValue;
    }
    return values;
}

NSString* EmbeddedTrampolinePath(void) {
    return [NSBundle.mainBundle.bundlePath stringByAppendingPathComponent:@"Mosaic/CLI/MosaicCLITrampoline"];
}

NSString* PrepareSyntheticBundle(const std::filesystem::path& hostPath, NSData* rawImage,
                                 NSError** error) {
    NSString* digest = SHA256Hex(rawImage);
    NSString* shortDigest = [digest substringToIndex:MIN((NSUInteger)24, digest.length)];
    NSURL* caches = [NSFileManager.defaultManager URLForDirectory:NSCachesDirectory
        inDomain:NSUserDomainMask appropriateForURL:nil create:YES error:error];
    if (caches == nil) return nil;
    NSURL* root = [[caches URLByAppendingPathComponent:@"MosaicCLI" isDirectory:YES]
        URLByAppendingPathComponent:[NSString stringWithFormat:@"v%@-%@", kCLIBundleVersion, shortDigest]
        isDirectory:YES];
    NSURL* bundle = [root URLByAppendingPathComponent:@"CLI.app" isDirectory:YES];
    NSString* mainPath = [bundle.path stringByAppendingPathComponent:@"Contents/MacOS/MosaicCLITrampoline"];
    NSString* payloadPath = [bundle.path stringByAppendingPathComponent:@"Contents/Frameworks/MosaicCLIPayload"];
    if ([NSFileManager.defaultManager fileExistsAtPath:mainPath] &&
        [NSFileManager.defaultManager fileExistsAtPath:payloadPath]) return bundle.path;

    NSURL* temporary = [[root URLByDeletingLastPathComponent] URLByAppendingPathComponent:
        [NSString stringWithFormat:@".cli-%@-%@.tmp", shortDigest, NSUUID.UUID.UUIDString]
        isDirectory:YES];
    NSFileManager* fm = NSFileManager.defaultManager;
    [fm removeItemAtURL:temporary error:nil];
    NSURL* temporaryBundle = [temporary URLByAppendingPathComponent:@"CLI.app" isDirectory:YES];
    NSURL* macOS = [temporaryBundle URLByAppendingPathComponent:@"Contents/MacOS" isDirectory:YES];
    NSURL* frameworks = [temporaryBundle URLByAppendingPathComponent:@"Contents/Frameworks" isDirectory:YES];
    if (![fm createDirectoryAtURL:macOS withIntermediateDirectories:YES attributes:nil error:error] ||
        ![fm createDirectoryAtURL:frameworks withIntermediateDirectories:YES attributes:nil error:error]) {
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }

    NSString* trampoline = EmbeddedTrampolinePath();
    if (![fm fileExistsAtPath:trampoline] ||
        ![fm copyItemAtPath:trampoline
                     toPath:[macOS.path stringByAppendingPathComponent:@"MosaicCLITrampoline"] error:error]) {
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }

    NSError* patchError = nil;
    NSData* payload = MOSAICPatchHostToolMachO(rawImage, @"MosaicCLIPayload", &patchError);
    if (payload == nil || ![payload writeToFile:[frameworks.path stringByAppendingPathComponent:@"MosaicCLIPayload"]
                                      options:NSDataWritingAtomic error:&patchError]) {
        if (error != nullptr) *error = patchError;
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }
    [fm setAttributes:@{NSFilePosixPermissions:@0755}
          ofItemAtPath:[macOS.path stringByAppendingPathComponent:@"MosaicCLITrampoline"] error:nil];
    [fm setAttributes:@{NSFilePosixPermissions:@0755}
          ofItemAtPath:[frameworks.path stringByAppendingPathComponent:@"MosaicCLIPayload"] error:nil];

    NSDictionary* info = @{
        @"CFBundleExecutable": @"MosaicCLITrampoline",
        @"CFBundleIdentifier": [NSString stringWithFormat:@"dev.mosaic.cli.%@", shortDigest],
        @"CFBundlePackageType": @"APPL",
        @"CFBundleVersion": kCLIBundleVersion,
        @"CFBundleShortVersionString": kCLIBundleVersion,
        @"MosaicOriginalExecutable": [NSString stringWithUTF8String:hostPath.filename().string().c_str()] ?: @"tool",
    };
    if (![info writeToFile:[temporaryBundle.path stringByAppendingPathComponent:@"Contents/Info.plist"]
                 atomically:YES]) {
        if (error != nullptr) *error = [NSError errorWithDomain:@"dev.mosaic.cli" code:2
            userInfo:@{NSLocalizedDescriptionKey:MOSAICL(@"runtime.preparation.cannot_write_synthetic_cli_info_plist")}];
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }

    [fm createDirectoryAtURL:[root URLByDeletingLastPathComponent]
  withIntermediateDirectories:YES attributes:nil error:nil];
    [fm removeItemAtURL:root error:nil];
    if (![fm moveItemAtURL:temporary toURL:root error:error]) {
        [fm removeItemAtURL:temporary error:nil];
        return nil;
    }
    return bundle.path;
}

class InstalledExecutableLauncher final : public ExecutableLauncher {
public:
    bool supportsExecutable(const std::filesystem::path& hostPath) const override {
        @autoreleasepool {
            NSData* image = [NSData dataWithContentsOfFile:
                [NSString stringWithUTF8String:hostPath.string().c_str()] options:NSDataReadingMappedIfSafe error:nil];
            if (image == nil) return false;
            MOSAICMachOInfo* info = MOSAICParseMachO(image, nil);
            return info != nil && info.filetype == MH_EXECUTE;
        }
    }

    CommandResult runExecutable(const std::filesystem::path& hostPath,
                                const std::vector<std::string>& arguments,
                                CommandEnvironment environment,
                                std::string_view standardInput) override {
        @autoreleasepool {
            NSString* nativePath = [NSString stringWithUTF8String:hostPath.string().c_str()];
            NSData* image = [NSData dataWithContentsOfFile:nativePath options:NSDataReadingMappedIfSafe error:nil];
            if (image == nil) return Failure(126, @"cannot read installed executable");
            NSError* error = nil;
            NSString* bundlePath = PrepareSyntheticBundle(hostPath, image, &error);
            if (bundlePath.length == 0) return Failure(126, error.localizedDescription ?: @"cannot prepare CLI bundle");

            NSFileManager* fm = NSFileManager.defaultManager;
            NSString* root = [NSString stringWithUTF8String:environment.root.string().c_str()];
            NSString* cwd = [NSString stringWithUTF8String:environment.cwd.string().c_str()];
            NSString* invocationRoot = [root stringByAppendingPathComponent:
                [NSString stringWithFormat:@"tmp/.mosaic-cli/%@", NSUUID.UUID.UUIDString]];
            if (![fm createDirectoryAtPath:invocationRoot withIntermediateDirectories:YES attributes:nil error:&error])
                return Failure(74, error.localizedDescription ?: @"cannot create CLI invocation directory");

            NSString* stdinPath = [invocationRoot stringByAppendingPathComponent:@"stdin"];
            NSString* stdoutPath = [invocationRoot stringByAppendingPathComponent:@"stdout"];
            NSString* stderrPath = [invocationRoot stringByAppendingPathComponent:@"stderr"];
            NSString* contextPath = [invocationRoot stringByAppendingPathComponent:@"context.plist"];
            if (!standardInput.empty()) {
                NSData* input = [NSData dataWithBytes:standardInput.data() length:standardInput.size()];
                if (![input writeToFile:stdinPath options:NSDataWritingAtomic error:&error]) {
                    [fm removeItemAtPath:invocationRoot error:nil];
                    return Failure(74, error.localizedDescription ?: @"cannot stage CLI stdin");
                }
            }

            NSDictionary* context = @{
                @"environment": EnvironmentDictionary(environment),
                @"root": root,
                @"workingDirectory": cwd,
                @"executableIdentity": GuestPath(environment.root, hostPath),
                @"stdin": standardInput.empty() ? @"" : stdinPath,
                @"stdout": stdoutPath,
                @"stderr": stderrPath,
            };
            if (![context writeToFile:contextPath atomically:YES]) {
                [fm removeItemAtPath:invocationRoot error:nil];
                return Failure(74, @"cannot write CLI invocation context");
            }

            NSMutableArray<NSString*>* guestArguments = [NSMutableArray arrayWithObject:contextPath];
            for (const auto& argument : arguments) {
                NSString* value = [NSString stringWithUTF8String:argument.c_str()];
                if (value != nil) [guestArguments addObject:value];
            }

            __block MOSAICGuestLaunchResult* terminal = nil;
            dispatch_semaphore_t completion = dispatch_semaphore_create(0);
            MOSAICGuestLaunchResult* launch = MOSAICLaunchGuest(
                bundlePath, guestArguments, nil, ^(MOSAICGuestLaunchResult* result) {
                    terminal = result;
                    dispatch_semaphore_signal(completion);
                });
            if (!launch.ran) {
                [fm removeItemAtPath:invocationRoot error:nil];
                return Failure(126, launch.message ?: launch.title);
            }
            MOSAICGuestLaunchResult* finalResult = launch;
            if (launch.remainsRunning) {
                const dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW,
                    (int64_t)(kCLICompletionTimeout * NSEC_PER_SEC));
                if (dispatch_semaphore_wait(completion, deadline) != 0) {
                    if (launch.inputKey.length > 0)
                        (void)MOSAICRequestGuestTermination(launch.inputKey, @"CLI timeout");
                    [fm removeItemAtPath:invocationRoot error:nil];
                    return Failure(124, @"command timed out in isolated runner");
                }
                if (terminal != nil) finalResult = terminal;
            }

            CommandResult result;
            result.exitCode = (int)finalResult.exitCode;
            NSData* output = [NSData dataWithContentsOfFile:stdoutPath];
            NSData* diagnostic = [NSData dataWithContentsOfFile:stderrPath];
            if (output.length != 0)
                result.stdoutText.assign((const char*)output.bytes, output.length);
            if (diagnostic.length != 0)
                result.stderrText.assign((const char*)diagnostic.bytes, diagnostic.length);
            if (!finalResult.ran && result.exitCode == 0) result.exitCode = 126;
            [fm removeItemAtPath:invocationRoot error:nil];
            return result;
        }
    }
};
} // namespace

std::shared_ptr<mosaic::process::ExecutableLauncher> MOSAICCreateInstalledExecutableLauncher() {
    return std::make_shared<InstalledExecutableLauncher>();
}
