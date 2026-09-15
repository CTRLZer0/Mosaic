/*
 * Mosaic — local development guest execution.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: non-iOS dlopen path used by host-side development builds. Isolated
 * runner execution on iOS lives in MosaicRunnerExecution.mm.
 */
#import "MosaicLaunchInternal.h"

#import <TargetConditionals.h>

#if !TARGET_OS_IOS

#import <dlfcn.h>
#import <mach-o/dyld.h>
#import <mach-o/loader.h>
#import <unistd.h>
#include <crt_externs.h>
#include <mosaic/runtime/DarwinMainABI.h>
#include <mosaic/runtime/DarwinProcessContext.h>
#import "MosaicLocalization.h"

namespace {

struct ProcessGlobalsScope {
    MosaicDarwinProcessGlobals globals{};
    bool active = false;

    void install(int argc, char** argv, char** envp) {
        mosaicDarwinInstallProcessGlobals(&globals, argc, argv, envp);
        active = true;
    }

    ~ProcessGlobalsScope() {
        if (active) mosaicDarwinRestoreProcessGlobals(&globals);
    }
};

MosaicDarwinMainFunc LoadEntrySymbol(void* handle, NSString* dylibPath) {
    NSString* canonicalTarget = dylibPath.stringByStandardizingPath.stringByResolvingSymlinksInPath;
    for (uint32_t index = 0; index < _dyld_image_count(); ++index) {
        const char* imageName = _dyld_get_image_name(index);
        if (imageName == nullptr) continue;
        NSString* candidate = [[[NSString alloc] initWithUTF8String:imageName]
            stringByStandardizingPath].stringByResolvingSymlinksInPath;
        if (![candidate isEqualToString:canonicalTarget]) continue;
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(index));
        MosaicDarwinEntryInfo info{};
        if (mosaicDarwinResolveLCMain(header, _dyld_get_image_vmaddr_slide(index), &info) ==
            MOSAIC_DARWIN_ENTRY_OK) {
            return reinterpret_cast<MosaicDarwinMainFunc>(info.runtimeAddress);
        }
        break;
    }

    void* symbol = dlsym(handle, "main");
    if (symbol == nullptr) return nullptr;
    Dl_info info{};
    if (dladdr(symbol, &info) == 0) return nullptr;
    NSString* owner = info.dli_fname != nullptr
        ? [[[NSString alloc] initWithUTF8String:info.dli_fname]
            stringByStandardizingPath].stringByResolvingSymlinksInPath : nil;
    return [owner isEqualToString:canonicalTarget]
        ? reinterpret_cast<MosaicDarwinMainFunc>(symbol) : nullptr;
}

int RunWithOutputCapture(MosaicDarwinMainFunc entry, int argc, char** argv,
                         char** envp, char** apple,
                         void (^outputHandler)(NSString* line)) {
    int fds[2];
    if (pipe(fds) != 0) return entry(argc, argv, envp, apple);
    const int readFD = fds[0];
    const int writeFD = fds[1];
    const int savedStdout = dup(STDOUT_FILENO);
    const int savedStderr = dup(STDERR_FILENO);
    dup2(writeFD, STDOUT_FILENO);
    dup2(writeFD, STDERR_FILENO);
    close(writeFD);

    dispatch_queue_t readerQueue = dispatch_queue_create("dev.mosaic.output", nullptr);
    dispatch_async(readerQueue, ^{
        NSMutableData* buffer = [NSMutableData data];
        uint8_t chunk[4096];
        ssize_t count = 0;
        while ((count = read(readFD, chunk, sizeof(chunk))) > 0) {
            [buffer appendBytes:chunk length:(NSUInteger)count];
            NSRange newlineRange;
            NSData* newline = [NSData dataWithBytes:"\n" length:1];
            while ((newlineRange = [buffer rangeOfData:newline options:0
                                                 range:NSMakeRange(0, buffer.length)]).location != NSNotFound) {
                NSData* lineData = [buffer subdataWithRange:NSMakeRange(0, newlineRange.location)];
                [buffer replaceBytesInRange:NSMakeRange(0, newlineRange.location + 1)
                                   withBytes:nullptr length:0];
                if (lineData.length > 0 && outputHandler != nil) {
                    NSString* line = [[NSString alloc] initWithData:lineData encoding:NSUTF8StringEncoding];
                    outputHandler(line ?: @"");
                }
            }
            constexpr NSUInteger kMaximumCarryBytes = 64 * 1024;
            while (buffer.length > kMaximumCarryBytes) {
                NSData* fragment = [buffer subdataWithRange:NSMakeRange(0, kMaximumCarryBytes)];
                [buffer replaceBytesInRange:NSMakeRange(0, kMaximumCarryBytes)
                                   withBytes:nullptr length:0];
                if (outputHandler != nil) {
                    NSString* line = [[NSString alloc] initWithData:fragment encoding:NSUTF8StringEncoding];
                    if (line == nil) line = [[NSString alloc] initWithData:fragment encoding:NSISOLatin1StringEncoding];
                    outputHandler(line ?: @"");
                }
            }
        }
        if (buffer.length > 0 && outputHandler != nil) {
            NSString* line = [[NSString alloc] initWithData:buffer encoding:NSUTF8StringEncoding];
            outputHandler(line ?: @"");
        }
        close(readFD);
    });

    const int exitCode = entry(argc, argv, envp, apple);
    dup2(savedStdout, STDOUT_FILENO);
    dup2(savedStderr, STDERR_FILENO);
    close(savedStdout);
    close(savedStderr);
    dispatch_sync(readerQueue, ^{});
    return exitCode;
}

}  // namespace

MOSAICGuestLaunchResult* MOSAICLaunchSignedGuestLocally(
    NSString* bundlePath,
    NSString* dylibPath,
    NSArray<NSString*>* validatedArguments,
    NSDate* startedAt,
    void (^outputHandler)(NSString* line)) {
    MOSAICGuestLaunchResult* result = [[MOSAICGuestLaunchResult alloc] init];

    NSData* diagData = [NSData dataWithContentsOfFile:dylibPath
                                              options:NSDataReadingMappedIfSafe
                                                error:nil];
    uint32_t diagMagic = 0;
    if (diagData.length >= 4) diagMagic = *static_cast<const uint32_t*>(diagData.bytes);
    NSDictionary* diagAttrs = [NSFileManager.defaultManager attributesOfItemAtPath:dylibPath error:nil];
    NSString* appSupport = [NSFileManager.defaultManager
        URLForDirectory:NSApplicationSupportDirectory inDomain:NSUserDomainMask
      appropriateForURL:nil create:NO error:nil].path;
    NSString* mtimeString = [diagAttrs[NSFileModificationDate] description];
    fprintf(stderr, "[MOSAIC] dlopen target: %s size=%lu magic=0x%08X mtime=%s\n",
            dylibPath.fileSystemRepresentation, (unsigned long)diagData.length,
            (unsigned)diagMagic, mtimeString.UTF8String);
    fprintf(stderr, "[MOSAIC] home=%s container=%s\n", NSHomeDirectory().UTF8String,
            appSupport.UTF8String);

    NSMutableArray<NSString*>* fullArguments = [NSMutableArray arrayWithObject:dylibPath];
    [fullArguments addObjectsFromArray:validatedArguments ?: @[]];
    const int argc = static_cast<int>(fullArguments.count);
    std::vector<std::string> ownedArguments;
    ownedArguments.reserve(fullArguments.count);
    for (NSString* argument in fullArguments)
        ownedArguments.emplace_back(argument.fileSystemRepresentation ?: "");
    std::vector<char*> argv;
    argv.reserve(ownedArguments.size() + 1);
    for (auto& argument : ownedArguments) argv.push_back(argument.data());
    argv.push_back(nullptr);

    char** envp = mosaicDarwinEffectiveEnvironment(nullptr);
    ProcessGlobalsScope processGlobals;
    processGlobals.install(argc, argv.data(), envp);

    std::string appleExecutable = "executable_path=";
    appleExecutable += dylibPath.fileSystemRepresentation ?: "";
    char* apple[] = {appleExecutable.data(), nullptr};

    // Match Darwin process startup ordering: image initializers run after the
    // process globals exist but before LC_MAIN is invoked.
    void* handle = dlopen(dylibPath.fileSystemRepresentation, RTLD_LAZY | RTLD_GLOBAL | RTLD_FIRST);
    if (handle == nullptr) {
        result.ran = NO;
        result.title = MOSAICL(@"runtime.launch.guest_launch_failed");
        const char* reason = dlerror();
        result.message = reason != nullptr ? [NSString stringWithUTF8String:reason]
                                           : @"dlopen non è riuscito a caricare il guest.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    MosaicDarwinMainFunc entry = LoadEntrySymbol(handle, dylibPath);
    if (entry == nullptr) {
        result.ran = NO;
        result.title = MOSAICL(@"runtime.launch.guest_has_no_entry_point");
        result.message = @"The guest does not expose a valid LC_MAIN.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    const int exitCode = RunWithOutputCapture(
        entry, argc, argv.data(), envp, apple, outputHandler);

    result.ran = YES;
    result.title = MOSAICL(@"runtime.guest_terminated");
    result.message = [NSString stringWithFormat:@"%@ (exit code %d)",
                                                bundlePath.lastPathComponent, exitCode];
    result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
    return result;
}

#endif  // !TARGET_OS_IOS
