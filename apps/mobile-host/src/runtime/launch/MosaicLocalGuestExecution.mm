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
#import "MosaicLocalization.h"

namespace {

uint64_t GuestEntryOffset(void* imageHeader) {
    const auto* header = static_cast<const mach_header_64*>(imageHeader);
    if (header == nullptr || header->magic != MH_MAGIC_64) return 0;
    const uint8_t* cursor = static_cast<const uint8_t*>(imageHeader) + sizeof(mach_header_64);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const auto* command = reinterpret_cast<const load_command*>(cursor);
        if (command->cmd == LC_MAIN) {
            const auto* entry = reinterpret_cast<const entry_point_command*>(cursor);
            return entry->entryoff;
        }
        cursor += command->cmdsize;
    }
    return 0;
}

int (*LoadEntrySymbol(void* handle, NSString* dylibPath))(int, char**) {
    auto symbolEntry = reinterpret_cast<int (*)(int, char**)>(dlsym(handle, "main"));
    if (symbolEntry != nullptr) return symbolEntry;

    NSString* canonicalTarget = dylibPath.stringByStandardizingPath;
    for (uint32_t index = 0; index < _dyld_image_count(); ++index) {
        const char* imageName = _dyld_get_image_name(index);
        if (imageName == nullptr) continue;
        NSString* candidate = [[NSString stringWithUTF8String:imageName] stringByStandardizingPath];
        if (![candidate isEqualToString:canonicalTarget]) continue;
        const mach_header* header = _dyld_get_image_header(index);
        const uint64_t entryOffset = GuestEntryOffset((void*)header);
        if (entryOffset != 0)
            return reinterpret_cast<int (*)(int, char**)>((const uint8_t*)header + entryOffset);
    }
    return nullptr;
}

int RunWithOutputCapture(int (*entry)(int, char**), int argc, char** argv,
                         void (^outputHandler)(NSString* line)) {
    int fds[2];
    if (pipe(fds) != 0) return entry(argc, argv);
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
        }
        if (buffer.length > 0 && outputHandler != nil) {
            NSString* line = [[NSString alloc] initWithData:buffer encoding:NSUTF8StringEncoding];
            outputHandler(line ?: @"");
        }
        close(readFD);
    });

    const int exitCode = entry(argc, argv);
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

    int (*entry)(int, char**) = LoadEntrySymbol(handle, dylibPath);
    if (entry == nullptr) {
        result.ran = NO;
        result.title = MOSAICL(@"runtime.launch.guest_has_no_entry_point");
        result.message = @"The guest does not expose a valid LC_MAIN.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSMutableArray<NSString*>* fullArguments = [NSMutableArray arrayWithObject:dylibPath];
    [fullArguments addObjectsFromArray:validatedArguments ?: @[]];
    const int argc = static_cast<int>(fullArguments.count);
    char** argv = static_cast<char**>(calloc(static_cast<size_t>(argc) + 1u, sizeof(char*)));
    if (argv == nullptr) {
        result.ran = NO;
        result.title = MOSAICL(@"runtime.launch.guest_launch_failed");
        result.message = @"Insufficient memory while preparing argv.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    for (int index = 0; index < argc; ++index)
        argv[index] = const_cast<char*>(fullArguments[index].fileSystemRepresentation);
    argv[argc] = nullptr;
    const int exitCode = RunWithOutputCapture(entry, argc, argv, outputHandler);
    free(argv);

    result.ran = YES;
    result.title = MOSAICL(@"runtime.guest_terminated");
    result.message = [NSString stringWithFormat:@"%@ (exit code %d)",
                                                bundlePath.lastPathComponent, exitCode];
    result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
    return result;
}

#endif  // !TARGET_OS_IOS
