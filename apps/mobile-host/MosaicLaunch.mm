/*
 * Mosaic — guest launch bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preparation, staging and execution-request transport.
 * Changelog:
 * - 2026-08-29: replace periodic liveness watchdog with a process-lifetime kernel lock.
 * - 2026-08-29: replace startup polling with vnode-driven state/output observation.
 * - 2026-08-29: replace active-runner 4 Hz polling with vnode-driven supervision.
 * - 2026-08-29: bind iOS signing, staging, transport and lifecycle to runner-slot leases.
 * - 2026-08-27: make AOT preparation part of the launch pipeline.
 * - 2026-08-28: forward an explicit Qt style for device smoke diagnostics.
 */
#import "MosaicLaunch.h"

#import <dlfcn.h>
#import <mach-o/dyld.h>
#import <mach-o/fat.h>
#import <mach-o/loader.h>
#import <sys/file.h>
#import <sys/stat.h>
#import <TargetConditionals.h>
#import <fcntl.h>
#import <unistd.h>

#import "MosaicCertificate.h"
#import "MosaicMachO.h"
#import "MosaicRunnerSlotCoordinator.h"
#import "MosaicRunnerTransport.h"
#import "MosaicRuntime.h"
#import "MosaicSigner.h"

static NSString* const kAOTRelativePath = @"Contents/Resources/Mosaic/main.aot";
static NSString* const kDylibRelativePath = @"Contents/Resources/Mosaic/main.dylib";
static NSString* const kDylibCacheVersion = @"20";
static NSString* const kLegacyRunnerAppGroup = @"group.dev.mosaic.shared";
static NSString* const kLegacyRunnerExtensionIdentifier = @"dev.mosaic.Mobile.MosaicAOT";
// Bump whenever a compatibility framework gains/changes exported symbols:
// an existing staged bundle must be re-patched before the next dlopen.
static NSString* const kGuestBundleCacheVersion = @"16";

#if TARGET_OS_IOS
@interface NSExtension : NSObject
+ (nullable instancetype)extensionWithIdentifier:(NSString*)identifier
                                            error:(NSError**)error;
- (nullable NSUUID*)beginExtensionRequestWithInputItems:(NSArray*)inputItems
                                                   error:(NSError**)error;
@end
#endif

@implementation MOSAICGuestLaunchResult
@end

static NSString* const kRunnerInputDirectory = @"MosaicRunner/input";
static NSObject* MosaicInputWriteLock;
static uint64_t MosaicInputSequence = 0;

static NSString* MosaicSafeInputKey(NSString* inputKey) {
    if (inputKey.length == 0) return nil;
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString stringWithCapacity:inputKey.length];
    for (NSUInteger index = 0; index < inputKey.length; ++index) {
        unichar character = [inputKey characterAtIndex:index];
        if ([allowed characterIsMember:character]) [safe appendFormat:@"%C", character];
    }
    return safe.length == inputKey.length ? safe : nil;
}

BOOL MOSAICSendGuestInputEvent(NSString* inputKey, NSDictionary<NSString*, id>* event) {
#if TARGET_OS_IOS
    NSString* safeKey = MosaicSafeInputKey(inputKey);
    if (safeKey.length == 0 || ![event isKindOfClass:NSDictionary.class]) return NO;
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:kLegacyRunnerAppGroup];
    if (groupURL == nil) return NO;
    NSURL* directoryURL = [groupURL URLByAppendingPathComponent:kRunnerInputDirectory
                                                    isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directoryURL
                                withIntermediateDirectories:YES
                                                 attributes:nil error:nil]) return NO;
    NSMutableDictionary* payload = [event mutableCopy];
    static dispatch_once_t lockOnce;
    dispatch_once(&lockOnce, ^{ MosaicInputWriteLock = [[NSObject alloc] init]; });
    @synchronized(MosaicInputWriteLock) { payload[@"seq"] = @(++MosaicInputSequence); }
    NSData* data = [NSJSONSerialization dataWithJSONObject:payload options:0 error:nil];
    if (data == nil) return NO;
    NSMutableData* line = [data mutableCopy];
    const uint8_t newline = '\n';
    [line appendBytes:&newline length:1];
    NSURL* inputURL = [directoryURL URLByAppendingPathComponent:
        [safeKey stringByAppendingPathExtension:@"jsonl"]];
    int fd = open(inputURL.fileSystemRepresentation, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) return NO;
    ssize_t written = 0;
    @synchronized(MosaicInputWriteLock) {
        const uint8_t* bytes = (const uint8_t*)line.bytes;
        const ssize_t length = (ssize_t)line.length;
        while (written < length) {
            ssize_t count = write(fd, bytes + written, (size_t)(length - written));
            if (count <= 0) break;
            written += count;
        }
    }
    close(fd);
    return written == (ssize_t)line.length;
#else
    (void)inputKey; (void)event; return NO;
#endif
}

static NSString* GuestExecutablePath(NSString* bundlePath) {
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:
        [bundlePath stringByAppendingPathComponent:@"Contents/Info.plist"]];
    NSString* executable = info[@"CFBundleExecutable"];
    if (executable.length == 0) return nil;
    return [bundlePath stringByAppendingPathComponent:
        [@"Contents/MacOS" stringByAppendingPathComponent:executable]];
}

static NSString* GuestLeaseAppKey(NSString* bundlePath) {
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:
        [bundlePath stringByAppendingPathComponent:@"Contents/Info.plist"]] ?: @{};
    NSString* identifier = info[@"CFBundleIdentifier"];
    return identifier.length > 0 ? identifier : bundlePath.stringByStandardizingPath;
}

static NSData* GuestExecutableSlice(NSString* bundlePath, NSError** error) {
    NSString* executablePath = GuestExecutablePath(bundlePath);
    NSData* file = executablePath != nil
        ? [NSData dataWithContentsOfFile:executablePath options:NSDataReadingMappedIfSafe error:error]
        : nil;
    if (file.length < sizeof(uint32_t)) {
        if (error != nullptr && *error == nil) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:3 userInfo:@{
                NSLocalizedDescriptionKey : @"Eseguibile guest mancante o troncato."
            }];
        }
        return nil;
    }
    const uint8_t* bytes = (const uint8_t*)file.bytes;
    const uint32_t magic = *(const uint32_t*)bytes;
    if (magic == MH_MAGIC_64) return file;
    if (magic != FAT_MAGIC && magic != FAT_CIGAM &&
        magic != FAT_MAGIC_64 && magic != FAT_CIGAM_64) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:4 userInfo:@{
                NSLocalizedDescriptionKey : @"L'eseguibile guest non è un Mach-O ARM64."
            }];
        }
        return nil;
    }

    const BOOL swapped = magic == FAT_CIGAM || magic == FAT_CIGAM_64;
    const BOOL wide = magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64;
    const struct fat_header* header = (const struct fat_header*)bytes;
    const uint32_t count = swapped ? CFSwapInt32BigToHost(header->nfat_arch) : header->nfat_arch;
    const uint64_t tableSize = sizeof(struct fat_header) +
        (uint64_t)count * (wide ? sizeof(struct fat_arch_64) : sizeof(struct fat_arch));
    if (count == 0 || count > 64 || tableSize > file.length) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:5 userInfo:@{
                NSLocalizedDescriptionKey : @"Tabella universal Mach-O non valida."
            }];
        }
        return nil;
    }
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t cpuType = 0; uint64_t offset = 0; uint64_t size = 0;
        if (wide) {
            const struct fat_arch_64* arch =
                (const struct fat_arch_64*)(bytes + sizeof(struct fat_header)) + index;
            cpuType = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt64BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt64BigToHost(arch->size) : arch->size;
        } else {
            const struct fat_arch* arch =
                (const struct fat_arch*)(bytes + sizeof(struct fat_header)) + index;
            cpuType = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt32BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt32BigToHost(arch->size) : arch->size;
        }
        if (cpuType != CPU_TYPE_ARM64) continue;
        if (offset > file.length || size > file.length - offset) break;
        return [file subdataWithRange:NSMakeRange((NSUInteger)offset, (NSUInteger)size)];
    }
    if (error != nullptr) {
        *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:6 userInfo:@{
            NSLocalizedDescriptionKey : @"Il bundle non contiene una slice ARM64."
        }];
    }
    return nil;
}

static const uint32_t kMHNoDynamicAccess = 0x00000400;

static BOOL CachedDylibUsable(NSString* dylibPath, NSString* versionPath,
                              NSString* expectedVersion) {
    NSString* cachedVersion = [NSString stringWithContentsOfFile:versionPath
                                                        encoding:NSUTF8StringEncoding error:nil];
    if (![cachedVersion isEqualToString:expectedVersion]) return NO;
    NSData* data = [NSData dataWithContentsOfFile:dylibPath options:NSDataReadingMappedIfSafe error:nil];
    if (data.length < 32) return NO;
    const struct mach_header_64* header = (const struct mach_header_64*)data.bytes;
    if (header->magic != MH_MAGIC_64 || header->filetype != MH_DYLIB) return NO;
    if ((header->flags & kMHNoDynamicAccess) != 0 ||
        header->sizeofcmds > data.length - sizeof(*header)) return NO;
    const uint8_t* cursor = (const uint8_t*)data.bytes + sizeof(*header);
    const uint8_t* commandsEnd = cursor + header->sizeofcmds;
    BOOL hasValidInstallName = NO;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        if ((size_t)(commandsEnd - cursor) < sizeof(struct load_command)) return NO;
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmdsize < sizeof(struct load_command) ||
            command->cmdsize > (uint32_t)(commandsEnd - cursor)) return NO;
        if (command->cmd == LC_ID_DYLIB) {
            if (command->cmdsize < sizeof(struct dylib_command)) return NO;
            const struct dylib_command* dylib = (const struct dylib_command*)cursor;
            const uint32_t nameOffset = dylib->dylib.name.offset;
            if (nameOffset >= command->cmdsize ||
                memchr(cursor + nameOffset, '\0', command->cmdsize - nameOffset) == nullptr) return NO;
            hasValidInstallName = YES;
        }
        cursor += command->cmdsize;
    }
    return cursor == commandsEnd && hasValidInstallName;
}

static NSString* SignedDylibPath(NSString* bundlePath, NSString* cacheTag) {
    if (cacheTag.length == 0) return [bundlePath stringByAppendingPathComponent:kDylibRelativePath];
    NSString* relative = [NSString stringWithFormat:@"Contents/Resources/Mosaic/main.%@.dylib",
                                                    cacheTag];
    return [bundlePath stringByAppendingPathComponent:relative];
}

static NSString* PrepareSignedDylib(NSString* bundlePath,
                                    NSString* signingIdentifier,
                                    NSString* cacheTag,
                                    NSError** error) {
    NSString* aotPath = [bundlePath stringByAppendingPathComponent:kAOTRelativePath];
    NSString* dylibPath = SignedDylibPath(bundlePath, cacheTag);
    NSString* versionPath = [dylibPath stringByAppendingString:@".version"];
    NSString* expectedVersion = [NSString stringWithFormat:@"%@|%@",
                                  kDylibCacheVersion, signingIdentifier ?: @""];
    NSFileManager* fileManager = NSFileManager.defaultManager;

    if ([fileManager fileExistsAtPath:dylibPath] &&
        CachedDylibUsable(dylibPath, versionPath, expectedVersion)) {
        NSString* executablePath = GuestExecutablePath(bundlePath);
        NSDictionary* aotAttributes = [fileManager attributesOfItemAtPath:aotPath error:nil];
        NSDictionary* executableAttributes = [fileManager attributesOfItemAtPath:executablePath error:nil];
        NSDictionary* dylibAttributes = [fileManager attributesOfItemAtPath:dylibPath error:nil];
        NSDate* aotDate = aotAttributes[NSFileModificationDate] ?: [NSDate distantPast];
        NSDate* executableDate = executableAttributes[NSFileModificationDate] ?: [NSDate distantPast];
        NSDate* dylibDate = dylibAttributes[NSFileModificationDate] ?: [NSDate distantFuture];
        if ([dylibDate compare:aotDate] != NSOrderedAscending &&
            [dylibDate compare:executableDate] != NSOrderedAscending) return dylibPath;
    }

    NSError* innerError = nil;
    NSData* machO = GuestExecutableSlice(bundlePath, &innerError);
    if (machO == nil) { if (error != nullptr) *error = innerError; return nil; }
    NSData* patched = MOSAICPatchGuestMachO(machO, @"main.dylib", &innerError);
    if (patched == nil) { if (error != nullptr) *error = innerError; return nil; }

    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&innerError);
    if (identity == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:1 userInfo:@{
                NSLocalizedDescriptionKey : [NSString stringWithFormat:
                    @"Nessun certificato di firma disponibile. %@",
                    innerError.localizedDescription ?: @""]
            }];
        }
        return nil;
    }

    NSData* signedImage = MOSAICSignGuestMachO(patched, identity,
                                               signingIdentifier, &innerError);
    if (signedImage == nil) { if (error != nullptr) *error = innerError; return nil; }

    NSString* directory = [dylibPath stringByDeletingLastPathComponent];
    [fileManager createDirectoryAtPath:directory withIntermediateDirectories:YES
                            attributes:nil error:nil];
    NSString* temporaryPath = [directory stringByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", dylibPath.lastPathComponent,
                                   NSUUID.UUID.UUIDString]];
    if (![signedImage writeToFile:temporaryPath atomically:YES]) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:2 userInfo:@{
                NSLocalizedDescriptionKey : @"Impossibile scrivere il guest firmato."
            }];
        }
        return nil;
    }
    [fileManager removeItemAtPath:dylibPath error:nil];
    [fileManager removeItemAtPath:versionPath error:nil];
    if (![fileManager moveItemAtPath:temporaryPath toPath:dylibPath error:&innerError]) {
        if (error != nullptr) *error = innerError;
        return nil;
    }
    if (![expectedVersion writeToFile:versionPath atomically:YES
                              encoding:NSUTF8StringEncoding error:&innerError]) {
        [fileManager removeItemAtPath:dylibPath error:nil];
        if (error != nullptr) *error = innerError;
        return nil;
    }
    return dylibPath;
}

#if TARGET_OS_IOS
@interface MOSAICPreparedGuestBundle : NSObject
@property(nonatomic, strong) NSURL* bundleURL;
@property(nonatomic, copy) NSString* cacheKey;
@property(nonatomic, copy) NSString* executableRelativePath;
@property(nonatomic, assign) NSTimeInterval startupGracePeriod;
@end
@implementation MOSAICPreparedGuestBundle
@end

static NSData* OptionalARM64MachOSlice(NSString* path) {
    NSData* file = [NSData dataWithContentsOfFile:path options:NSDataReadingMappedIfSafe error:nil];
    if (file.length < sizeof(struct mach_header_64)) return nil;
    const uint8_t* bytes = (const uint8_t*)file.bytes;
    const uint32_t magic = *(const uint32_t*)bytes;
    if (magic == MH_MAGIC_64) {
        const struct mach_header_64* header = (const struct mach_header_64*)bytes;
        return header->cputype == CPU_TYPE_ARM64 ? file : nil;
    }
    if (magic != FAT_MAGIC && magic != FAT_CIGAM && magic != FAT_MAGIC_64 && magic != FAT_CIGAM_64)
        return nil;
    const BOOL swapped = magic == FAT_CIGAM || magic == FAT_CIGAM_64;
    const BOOL wide = magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64;
    const struct fat_header* header = (const struct fat_header*)bytes;
    const uint32_t count = swapped ? CFSwapInt32BigToHost(header->nfat_arch) : header->nfat_arch;
    const uint64_t tableSize = sizeof(struct fat_header) +
        (uint64_t)count * (wide ? sizeof(struct fat_arch_64) : sizeof(struct fat_arch));
    if (count == 0 || count > 64 || tableSize > file.length) return nil;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t cpuType = 0; uint64_t offset = 0; uint64_t size = 0;
        if (wide) {
            const struct fat_arch_64* arch =
                (const struct fat_arch_64*)(bytes + sizeof(struct fat_header)) + index;
            cpuType = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt64BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt64BigToHost(arch->size) : arch->size;
        } else {
            const struct fat_arch* arch =
                (const struct fat_arch*)(bytes + sizeof(struct fat_header)) + index;
            cpuType = swapped ? CFSwapInt32BigToHost(arch->cputype) : arch->cputype;
            offset = swapped ? CFSwapInt32BigToHost(arch->offset) : arch->offset;
            size = swapped ? CFSwapInt32BigToHost(arch->size) : arch->size;
        }
        if (cpuType == CPU_TYPE_ARM64 && offset <= file.length && size <= file.length - offset)
            return [file subdataWithRange:NSMakeRange((NSUInteger)offset, (NSUInteger)size)];
    }
    return nil;
}

static NSString* SafeCacheComponent(NSString* value) {
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSArray<NSString*>* pieces = [value componentsSeparatedByCharactersInSet:allowed.invertedSet];
    NSString* safe = [pieces componentsJoinedByString:@"_"];
    return safe.length > 0 ? safe : @"guest";
}

static NSString* GuestBundleCacheKey(NSString* bundlePath) {
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:
        [bundlePath stringByAppendingPathComponent:@"Contents/Info.plist"]] ?: @{};
    NSString* executablePath = GuestExecutablePath(bundlePath);
    NSDictionary* attributes = [NSFileManager.defaultManager attributesOfItemAtPath:executablePath error:nil] ?: @{};
    unsigned long long size = [attributes[NSFileSize] unsignedLongLongValue];
    long long modified = (long long)[attributes[NSFileModificationDate] timeIntervalSince1970];
    NSString* raw = [NSString stringWithFormat:@"%@-%@-%@-%llu-%lld-v%@",
        info[@"CFBundleIdentifier"] ?: bundlePath.lastPathComponent,
        info[@"CFBundleShortVersionString"] ?: @"0", info[@"CFBundleVersion"] ?: @"0",
        size, modified, kGuestBundleCacheVersion];
    return SafeCacheComponent(raw);
}

static BOOL ReplaceFileAtomically(NSData* data, NSString* path,
                                  NSNumber* permissions, NSError** error) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSString* temporary = [[path stringByDeletingLastPathComponent]
        stringByAppendingPathComponent:[NSString stringWithFormat:@".%@.%@.tmp",
            path.lastPathComponent, NSUUID.UUID.UUIDString]];
    if (![data writeToFile:temporary options:0 error:error]) return NO;
    if (permissions != nil)
        [fileManager setAttributes:@{NSFilePosixPermissions : permissions} ofItemAtPath:temporary error:nil];
    [fileManager removeItemAtPath:path error:nil];
    if (![fileManager moveItemAtPath:temporary toPath:path error:error]) {
        [fileManager removeItemAtPath:temporary error:nil];
        return NO;
    }
    return YES;
}

static MOSAICPreparedGuestBundle* PrepareSharedGuestBundle(
    NSString* bundlePath, NSString* signedMainPath,
    NSString* appGroupIdentifier, NSString* runnerExtensionIdentifier,
    void (^outputHandler)(NSString* line), NSError** error) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* groupURL = [fileManager
        containerURLForSecurityApplicationGroupIdentifier:appGroupIdentifier];
    if (groupURL == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:20 userInfo:@{
                NSLocalizedDescriptionKey : @"Il contenitore della runner slot non è accessibile."
            }];
        }
        return nil;
    }

    NSString* cacheKey = GuestBundleCacheKey(bundlePath);
    NSURL* cacheRoot = [[groupURL URLByAppendingPathComponent:@"MosaicRunner/bundles" isDirectory:YES]
        URLByAppendingPathComponent:cacheKey isDirectory:YES];
    NSURL* cachedBundle = [cacheRoot URLByAppendingPathComponent:@"Guest.app" isDirectory:YES];
    NSURL* marker = [cacheRoot URLByAppendingPathComponent:@"ready.version"];
    NSString* readyVersion = [NSString stringWithContentsOfURL:marker encoding:NSUTF8StringEncoding error:nil];
    NSString* executableName = GuestExecutablePath(bundlePath).lastPathComponent;
    NSString* executableRelative = [@"Contents/MacOS"
        stringByAppendingPathComponent:executableName ?: @"MosaicGuest"];
    if ([readyVersion isEqualToString:kGuestBundleCacheVersion] &&
        [fileManager fileExistsAtPath:[cachedBundle.path stringByAppendingPathComponent:executableRelative]]) {
        MOSAICPreparedGuestBundle* prepared = [[MOSAICPreparedGuestBundle alloc] init];
        prepared.bundleURL = cachedBundle; prepared.cacheKey = cacheKey;
        prepared.executableRelativePath = executableRelative;
        prepared.startupGracePeriod = [fileManager fileExistsAtPath:
            [cachedBundle.path stringByAppendingPathComponent:@"Contents/Frameworks"]] ? 5.0 : 0.5;
        return prepared;
    }

    if (outputHandler != nil) outputHandler(@"Prima preparazione del bundle completo nella runner slot…");
    NSURL* bundlesRoot = [cacheRoot URLByDeletingLastPathComponent];
    if (![fileManager createDirectoryAtURL:bundlesRoot withIntermediateDirectories:YES
                                attributes:nil error:error]) return nil;
    NSURL* temporaryRoot = [bundlesRoot URLByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", cacheKey, NSUUID.UUID.UUIDString] isDirectory:YES];
    NSURL* temporaryBundle = [temporaryRoot URLByAppendingPathComponent:@"Guest.app" isDirectory:YES];
    [fileManager removeItemAtURL:temporaryRoot error:nil];
    if (![fileManager createDirectoryAtURL:temporaryRoot withIntermediateDirectories:YES attributes:nil error:error] ||
        ![fileManager copyItemAtURL:[NSURL fileURLWithPath:bundlePath] toURL:temporaryBundle error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil]; return nil;
    }

    NSString* stagedMain = [temporaryBundle.path stringByAppendingPathComponent:executableRelative];
    NSDictionary* mainAttributes = [fileManager attributesOfItemAtPath:stagedMain error:nil];
    [fileManager removeItemAtPath:stagedMain error:nil];
    if (![fileManager copyItemAtPath:signedMainPath toPath:stagedMain error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil]; return nil;
    }
    [fileManager setAttributes:@{NSFilePosixPermissions : mainAttributes[NSFilePosixPermissions] ?: @0755}
                  ofItemAtPath:stagedMain error:nil];

    NSError* identityError = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&identityError);
    if (identity == nil) {
        if (error != nullptr) *error = identityError;
        [fileManager removeItemAtURL:temporaryRoot error:nil]; return nil;
    }

    NSDirectoryEnumerator<NSURL*>* enumerator = [fileManager
        enumeratorAtURL:temporaryBundle
 includingPropertiesForKeys:@[ NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey ]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:^BOOL(NSURL* url, NSError* enumerationError) {
        if (error != nullptr && *error == nil) *error = enumerationError;
        return NO;
    }];
    NSUInteger signedDependencyCount = 0;
    for (NSURL* fileURL in enumerator) {
        @autoreleasepool {
            NSString* relative = [fileURL.path substringFromIndex:
                MIN(fileURL.path.length, temporaryBundle.path.length + 1)];
            if ([relative isEqualToString:executableRelative] ||
                [relative hasPrefix:@"Contents/Resources/Mosaic/"]) continue;
            NSNumber* regular = nil; NSNumber* symbolic = nil;
            [fileURL getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
            [fileURL getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
            if (!regular.boolValue || symbolic.boolValue) continue;
            NSData* image = OptionalARM64MachOSlice(fileURL.path);
            if (image == nil) continue;
            MOSAICMachOInfo* info = MOSAICParseMachO(image, nil);
            if (info == nil || (info.filetype != MH_EXECUTE && info.filetype != MH_DYLIB &&
                                info.filetype != MH_BUNDLE)) continue;
            const BOOL executableHandoffImage = info.filetype == MH_EXECUTE;
            NSError* patchError = nil;
            NSString* imageName = executableHandoffImage
                ? [NSString stringWithFormat:@"guest-%@.dylib", relative.lastPathComponent] : @"";
            NSData* patched = executableHandoffImage
                ? MOSAICPatchGuestMachO(image, imageName, &patchError)
                : MOSAICPatchGuestDylib(image, &patchError);
            image = nil;
            NSData* signedImage = patched != nil ? MOSAICSignGuestMachO(
                patched, identity, runnerExtensionIdentifier, &patchError) : nil;
            patched = nil;
            if (signedImage == nil && executableHandoffImage) {
                if (outputHandler != nil) outputHandler([NSString stringWithFormat:
                    @"SDK/AOT: helper non preparabile %@ (%@)", relative.lastPathComponent,
                    patchError.localizedDescription ?: @"layout non supportato"]);
                continue;
            }
            NSDictionary* attributes = [fileManager attributesOfItemAtPath:fileURL.path error:nil];
            if (signedImage == nil || !ReplaceFileAtomically(
                    signedImage, fileURL.path, attributes[NSFilePosixPermissions], &patchError)) {
                if (error != nullptr) {
                    *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:21 userInfo:@{
                        NSLocalizedDescriptionKey : [NSString stringWithFormat:
                            @"Preparazione di %@ fallita: %@", relative,
                            patchError.localizedDescription ?: @"errore sconosciuto"]
                    }];
                }
                [fileManager removeItemAtURL:temporaryRoot error:nil]; return nil;
            }
            ++signedDependencyCount;
            if (outputHandler != nil)
                outputHandler([NSString stringWithFormat:@"SDK/AOT: preparato %@", relative.lastPathComponent]);
        }
    }
    if (error != nullptr && *error != nil) {
        [fileManager removeItemAtURL:temporaryRoot error:nil]; return nil;
    }
    if (![kGuestBundleCacheVersion writeToURL:[temporaryRoot URLByAppendingPathComponent:@"ready.version"]
                                      atomically:YES encoding:NSUTF8StringEncoding error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil]; return nil;
    }
    [fileManager removeItemAtURL:cacheRoot error:nil];
    if (![fileManager moveItemAtURL:temporaryRoot toURL:cacheRoot error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil]; return nil;
    }
    if (outputHandler != nil) outputHandler([NSString stringWithFormat:
        @"Bundle AOT Slot pronto: %lu dipendenze native firmate.", (unsigned long)signedDependencyCount]);

    MOSAICPreparedGuestBundle* prepared = [[MOSAICPreparedGuestBundle alloc] init];
    prepared.bundleURL = cachedBundle; prepared.cacheKey = cacheKey;
    prepared.executableRelativePath = executableRelative;
    prepared.startupGracePeriod = [fileManager fileExistsAtPath:
        [cachedBundle.path stringByAppendingPathComponent:@"Contents/Frameworks"]] ? 5.0 : 0.5;
    return prepared;
}

static void RecycleRunnerLease(MOSAICRunnerLease* lease,
                               void (^outputHandler)(NSString* line)) {
    if (lease == nil) return;
    [[MOSAICRunnerSlotCoordinator sharedCoordinator] releaseLease:lease completion:^(NSError* error) {
        if (error != nil && outputHandler != nil) {
            outputHandler([NSString stringWithFormat:
                @"[MosaicRunner] sanitizzazione Slot%lu generation %llu fallita: %@",
                (unsigned long)lease.slotIndex, (unsigned long long)lease.generation,
                error.localizedDescription]);
        }
    }];
}

static void QuarantineRunnerLease(MOSAICRunnerLease* lease,
                                  void (^outputHandler)(NSString* line),
                                  NSString* reason) {
    if (lease == nil) return;
    [[MOSAICRunnerSlotCoordinator sharedCoordinator] quarantineLease:lease];
    if (outputHandler != nil) outputHandler([NSString stringWithFormat:
        @"[MosaicRunner] Slot%lu generation %llu in quarantena: %@",
        (unsigned long)lease.slotIndex, (unsigned long long)lease.generation,
        reason ?: @"terminazione non confermata"]);
}

static NSBundle* EmbeddedRunnerBundle(NSString* identifier) {
    NSString* pluginsPath = NSBundle.mainBundle.builtInPlugInsPath;
    NSArray<NSString*>* entries = pluginsPath.length > 0
        ? [NSFileManager.defaultManager contentsOfDirectoryAtPath:pluginsPath error:nil] : @[];
    for (NSString* entry in entries) {
        if (![entry.pathExtension.lowercaseString isEqualToString:@"appex"]) continue;
        NSBundle* bundle = [NSBundle bundleWithPath:[pluginsPath stringByAppendingPathComponent:entry]];
        if ([bundle.bundleIdentifier isEqualToString:identifier]) return bundle;
    }
    return nil;
}

static void StartEventDrivenRunnerSupervision(
    NSURL* outputURL, NSURL* responseURL, NSURL* responseDirectory,
    NSURL* requestDirectory, NSString* requestID, NSUInteger outputOffset,
    MOSAICRunnerLease* lease, NSDate* startedAt,
    void (^outputHandler)(NSString* line),
    MOSAICGuestTerminationHandler terminationHandler) {
    MOSAICRunnerLease* tailLease = [lease copy];
    dispatch_queue_t queue = dispatch_queue_create(
        "dev.mosaic.runner.supervision", DISPATCH_QUEUE_SERIAL);
    NSURL* livenessURL = [requestDirectory URLByAppendingPathComponent:@"liveness.lock"];

    int outputFD = open(outputURL.fileSystemRepresentation, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    int responseFD = open(responseDirectory.fileSystemRepresentation,
                          O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    int livenessFD = open(livenessURL.fileSystemRepresentation, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (outputFD < 0 || responseFD < 0 || livenessFD < 0) {
        if (outputFD >= 0) close(outputFD);
        if (responseFD >= 0) close(responseFD);
        if (livenessFD >= 0) close(livenessFD);
        QuarantineRunnerLease(tailLease, outputHandler,
                              @"impossibile armare la supervisione event-driven");
        return;
    }
    if (outputOffset > 0) (void)lseek(outputFD, (off_t)outputOffset, SEEK_SET);

    __block dispatch_source_t outputSource = nil;
    __block dispatch_source_t responseSource = nil;
    __block BOOL finalized = NO;
    __block BOOL sawFatalSignal = NO;
    __block NSDictionary* pendingTerminalState = nil;
    __block BOOL pendingIdentityMatches = NO;
    __block NSString* pendingTitle = nil;
    __block NSString* pendingMessage = nil;

    void (^finish)(BOOL, NSString*, NSString*, NSDictionary*) =
    ^(BOOL identityMatches, NSString* title, NSString* message, NSDictionary* state) {
        if (finalized) return;
        finalized = YES;

        dispatch_source_t outputToCancel = outputSource;
        dispatch_source_t responseToCancel = responseSource;
        outputSource = nil;
        responseSource = nil;
        if (outputToCancel != nil) dispatch_source_cancel(outputToCancel);
        if (responseToCancel != nil) dispatch_source_cancel(responseToCancel);

        MOSAICGuestLaunchResult* terminal = [[MOSAICGuestLaunchResult alloc] init];
        terminal.inputKey = requestID;
        terminal.ran = identityMatches && [state[@"state"] isEqualToString:@"completed"];
        terminal.remainsRunning = NO;
        terminal.title = title ?: @"Guest terminato";
        terminal.message = message ?: @"";
        terminal.duration = state[@"duration"] != nil
            ? [state[@"duration"] doubleValue]
            : [[NSDate date] timeIntervalSinceDate:startedAt];
        if (outputHandler != nil) outputHandler([NSString stringWithFormat:
            @"[MosaicRunner] stato finale Slot%lu/g%llu: %@%@",
            (unsigned long)tailLease.slotIndex,
            (unsigned long long)tailLease.generation,
            terminal.title,
            terminal.message.length > 0
                ? [NSString stringWithFormat:@" — %@", terminal.message] : @""]);
        if (terminationHandler != nil) terminationHandler(terminal);
        [NSFileManager.defaultManager removeItemAtURL:responseURL error:nil];
        [NSFileManager.defaultManager removeItemAtURL:requestDirectory error:nil];
        if (identityMatches) RecycleRunnerLease(tailLease, outputHandler);
        else QuarantineRunnerLease(tailLease, outputHandler,
                                   @"terminazione runner non autorevole");
    };

    void (^drainOutput)(void) = ^{
        uint8_t bytes[16 * 1024];
        NSMutableData* aggregate = [NSMutableData data];
        for (;;) {
            ssize_t count = read(outputFD, bytes, sizeof(bytes));
            if (count <= 0) break;
            [aggregate appendBytes:bytes length:(NSUInteger)count];
        }
        if (aggregate.length == 0) return;
        NSString* text = [[NSString alloc] initWithData:aggregate encoding:NSUTF8StringEncoding];
        if ([text rangeOfString:@"[MosaicRunner] guest fatal signal:"].location != NSNotFound)
            sawFatalSignal = YES;
        if (outputHandler != nil && text.length > 0)
            outputHandler([text stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet]);
    };

    void (^consumeResponse)(void) = ^{
        NSDictionary* state = [NSDictionary dictionaryWithContentsOfURL:responseURL];
        if (state == nil || [state[@"state"] isEqualToString:@"progress"]) return;
        NSNumber* terminalSlot = state[@"runnerSlot"];
        NSNumber* terminalGeneration = state[@"runnerGeneration"];
        BOOL identityMatches = terminalSlot != nil && terminalGeneration != nil &&
            terminalSlot.unsignedIntegerValue == tailLease.slotIndex &&
            terminalGeneration.unsignedLongLongValue == tailLease.generation;
        pendingTerminalState = state;
        pendingIdentityMatches = identityMatches;
        pendingTitle = identityMatches ? (state[@"title"] ?: @"Guest terminato")
                                       : @"Risposta runner scartata";
        pendingMessage = identityMatches ? (state[@"message"] ?: @"")
            : @"Slot/generation della risposta terminale non corrispondono alla lease.";
    };

    outputSource = dispatch_source_create(
        DISPATCH_SOURCE_TYPE_VNODE, (uintptr_t)outputFD,
        DISPATCH_VNODE_WRITE | DISPATCH_VNODE_EXTEND | DISPATCH_VNODE_RENAME |
            DISPATCH_VNODE_DELETE, queue);
    responseSource = dispatch_source_create(
        DISPATCH_SOURCE_TYPE_VNODE, (uintptr_t)responseFD,
        DISPATCH_VNODE_WRITE | DISPATCH_VNODE_EXTEND | DISPATCH_VNODE_RENAME |
            DISPATCH_VNODE_DELETE, queue);

    if (outputSource == nil || responseSource == nil) {
        if (outputSource != nil) {
            dispatch_source_set_cancel_handler(outputSource, ^{ close(outputFD); });
            dispatch_source_cancel(outputSource);
            dispatch_resume(outputSource);
        } else {
            close(outputFD);
        }
        if (responseSource != nil) {
            dispatch_source_set_cancel_handler(responseSource, ^{ close(responseFD); });
            dispatch_source_cancel(responseSource);
            dispatch_resume(responseSource);
        } else {
            close(responseFD);
        }
        close(livenessFD);
        QuarantineRunnerLease(tailLease, outputHandler, @"supervisore vnode non disponibile");
        return;
    }

    dispatch_source_set_event_handler(outputSource, ^{
        if (!finalized) drainOutput();
    });
    dispatch_source_set_cancel_handler(outputSource, ^{ close(outputFD); });
    dispatch_source_set_event_handler(responseSource, ^{
        if (!finalized) consumeResponse();
    });
    dispatch_source_set_cancel_handler(responseSource, ^{ close(responseFD); });

    dispatch_resume(outputSource);
    dispatch_resume(responseSource);
    dispatch_async(queue, ^{
        drainOutput();
        consumeResponse();
    });

    // flock() sleeps in the kernel until the runner process releases its
    // process-lifetime lease. There is no timer, heartbeat or periodic I/O.
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        int lockResult = -1;
        do {
            lockResult = flock(livenessFD, LOCK_EX);
        } while (lockResult != 0 && errno == EINTR);
        if (lockResult == 0) (void)flock(livenessFD, LOCK_UN);
        close(livenessFD);

        dispatch_async(queue, ^{
            if (finalized) return;
            drainOutput();
            consumeResponse();
            if (pendingTerminalState != nil) {
                finish(pendingIdentityMatches, pendingTitle, pendingMessage,
                       pendingTerminalState);
                return;
            }

            NSDictionary* state = @{
                @"state" : @"lost",
                @"duration" : @([[NSDate date] timeIntervalSinceDate:startedAt])
            };
            if (sawFatalSignal) {
                finish(NO, @"Guest crash rilevato",
                       @"Il processo runner è terminato dopo un segnale fatale senza produrre una risposta terminale autorevole.",
                       state);
            } else {
                finish(NO, @"Runner terminato senza stato",
                       lockResult == 0
                           ? @"La lease kernel di liveness è stata rilasciata senza una risposta terminale autorevole."
                           : @"La supervisione della lease kernel è terminata con un errore.",
                       state);
            }
        });
    });
}

static BOOL WaitForEventDrivenRunnerStartup(
    NSURL* outputURL,
    NSURL* outputDirectory,
    NSURL* responseURL,
    NSURL* responseDirectory,
    NSTimeInterval startupGracePeriod,
    void (^outputHandler)(NSString* line),
    NSDictionary** responseOut,
    NSDictionary** lastProgressOut,
    NSUInteger* outputOffsetOut,
    BOOL* fatalOut,
    BOOL* readyOut) {
    dispatch_queue_t queue = dispatch_queue_create(
        "dev.mosaic.runner.startup", DISPATCH_QUEUE_SERIAL);
    dispatch_semaphore_t signal = dispatch_semaphore_create(0);
    int outputDirectoryFD = open(outputDirectory.fileSystemRepresentation,
                                 O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    int responseDirectoryFD = open(responseDirectory.fileSystemRepresentation,
                                   O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (outputDirectoryFD < 0 || responseDirectoryFD < 0) {
        if (outputDirectoryFD >= 0) close(outputDirectoryFD);
        if (responseDirectoryFD >= 0) close(responseDirectoryFD);
        return NO;
    }

    __block dispatch_source_t outputSource = dispatch_source_create(
        DISPATCH_SOURCE_TYPE_VNODE, (uintptr_t)outputDirectoryFD,
        DISPATCH_VNODE_WRITE | DISPATCH_VNODE_EXTEND | DISPATCH_VNODE_RENAME |
            DISPATCH_VNODE_DELETE, queue);
    __block dispatch_source_t responseSource = dispatch_source_create(
        DISPATCH_SOURCE_TYPE_VNODE, (uintptr_t)responseDirectoryFD,
        DISPATCH_VNODE_WRITE | DISPATCH_VNODE_EXTEND | DISPATCH_VNODE_RENAME |
            DISPATCH_VNODE_DELETE, queue);
    __block dispatch_source_t graceTimer = nil;
    if (outputSource == nil || responseSource == nil) {
        if (outputSource != nil) dispatch_source_cancel(outputSource);
        if (responseSource != nil) dispatch_source_cancel(responseSource);
        close(outputDirectoryFD);
        close(responseDirectoryFD);
        return NO;
    }

    __block NSDictionary* response = nil;
    __block NSDictionary* lastProgress = nil;
    __block NSString* phase = nil;
    __block NSUInteger outputOffset = 0;
    __block BOOL fatal = NO;
    __block BOOL ready = NO;
    __block BOOL signaled = NO;

    void (^signalOnce)(void) = ^{
        if (signaled) return;
        signaled = YES;
        dispatch_semaphore_signal(signal);
    };

    void (^cancelGraceTimer)(void) = ^{
        if (graceTimer == nil) return;
        dispatch_source_cancel(graceTimer);
        graceTimer = nil;
    };

    void (^drainOutput)(void) = ^{
        NSData* output = [NSData dataWithContentsOfURL:outputURL
                                               options:NSDataReadingMappedIfSafe
                                                 error:nil];
        if (output.length < outputOffset) outputOffset = 0;
        if (output.length <= outputOffset) return;
        NSData* delta = [output subdataWithRange:
            NSMakeRange(outputOffset, output.length - outputOffset)];
        outputOffset = output.length;
        NSString* text = [[NSString alloc] initWithData:delta encoding:NSUTF8StringEncoding];
        if ([text rangeOfString:@"[MosaicRunner] guest fatal signal:"].location != NSNotFound) {
            fatal = YES;
            signalOnce();
        }
        if (outputHandler != nil && text.length > 0)
            outputHandler([text stringByTrimmingCharactersInSet:
                NSCharacterSet.newlineCharacterSet]);
    };

    void (^consumeResponse)(void) = ^{
        NSDictionary* state = [NSDictionary dictionaryWithContentsOfURL:responseURL];
        if (state == nil) return;
        response = state;
        if (![state[@"state"] isEqualToString:@"progress"]) {
            cancelGraceTimer();
            signalOnce();
            return;
        }

        lastProgress = state;
        NSString* nextPhase = state[@"phase"];
        BOOL changed = ![nextPhase isEqualToString:phase];
        phase = nextPhase;
        if (changed && ![phase isEqualToString:@"running"] &&
            outputHandler != nil && [state[@"message"] length] > 0) {
            outputHandler(state[@"message"]);
        }

        if (![phase isEqualToString:@"running"]) {
            cancelGraceTimer();
            return;
        }
        if (graceTimer != nil) return;

        graceTimer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
        if (graceTimer == nil) return;
        dispatch_source_set_timer(
            graceTimer,
            dispatch_time(DISPATCH_TIME_NOW,
                          (int64_t)(startupGracePeriod * (NSTimeInterval)NSEC_PER_SEC)),
            DISPATCH_TIME_FOREVER,
            (uint64_t)(25 * NSEC_PER_MSEC));
        dispatch_source_set_event_handler(graceTimer, ^{
            if ([phase isEqualToString:@"running"]) {
                ready = YES;
                signalOnce();
            }
        });
        dispatch_resume(graceTimer);
    };

    dispatch_source_set_event_handler(outputSource, ^{
        if (!signaled) drainOutput();
    });
    dispatch_source_set_cancel_handler(outputSource, ^{ close(outputDirectoryFD); });
    dispatch_source_set_event_handler(responseSource, ^{
        if (!signaled) consumeResponse();
    });
    dispatch_source_set_cancel_handler(responseSource, ^{ close(responseDirectoryFD); });
    dispatch_resume(outputSource);
    dispatch_resume(responseSource);
    dispatch_async(queue, ^{
        drainOutput();
        consumeResponse();
    });

    long waitResult = dispatch_semaphore_wait(
        signal,
        dispatch_time(DISPATCH_TIME_NOW, (int64_t)(180 * NSEC_PER_SEC)));
    dispatch_sync(queue, ^{
        drainOutput();
        consumeResponse();
    });
    cancelGraceTimer();
    dispatch_source_cancel(outputSource);
    dispatch_source_cancel(responseSource);

    if (responseOut != nullptr) *responseOut = response;
    if (lastProgressOut != nullptr) *lastProgressOut = lastProgress;
    if (outputOffsetOut != nullptr) *outputOffsetOut = outputOffset;
    if (fatalOut != nullptr) *fatalOut = fatal;
    if (readyOut != nullptr) *readyOut = ready;
    return waitResult == 0;
}
#endif

static uint64_t GuestEntryOffset(void* imageHeader) {
    const struct mach_header_64* header = (const struct mach_header_64*)imageHeader;
    if (header->magic != MH_MAGIC_64) return 0;
    const uint8_t* cursor = (const uint8_t*)imageHeader + sizeof(struct mach_header_64);
    for (uint32_t i = 0; i < header->ncmds; ++i) {
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmd == LC_MAIN) {
            const struct entry_point_command* entry = (const struct entry_point_command*)cursor;
            return entry->entryoff;
        }
        cursor += command->cmdsize;
    }
    return 0;
}

static int (*LoadEntrySymbol(void* handle, NSString* dylibPath))(int, char**) {
    int (*symbolEntry)(int, char**) = (int (*)(int, char**))dlsym(handle, "main");
    if (symbolEntry != NULL) return symbolEntry;
    NSString* canonicalTarget = dylibPath.stringByStandardizingPath;
    for (uint32_t index = 0; index < _dyld_image_count(); ++index) {
        const char* imageName = _dyld_get_image_name(index);
        if (imageName == NULL) continue;
        NSString* candidate = [[NSString stringWithUTF8String:imageName] stringByStandardizingPath];
        if (![candidate isEqualToString:canonicalTarget]) continue;
        const struct mach_header* header = _dyld_get_image_header(index);
        uint64_t entryOffset = GuestEntryOffset((void*)header);
        if (entryOffset != 0) return (int (*)(int, char**))((const uint8_t*)header + entryOffset);
    }
    return NULL;
}

static int RunWithOutputCapture(int (*entry)(int, char**), int argc, char** argv,
                                void (^outputHandler)(NSString* line)) {
    int fds[2];
    if (pipe(fds) != 0) return entry(argc, argv);
    const int readFD = fds[0]; const int writeFD = fds[1];
    const int savedStdout = dup(STDOUT_FILENO); const int savedStderr = dup(STDERR_FILENO);
    dup2(writeFD, STDOUT_FILENO); dup2(writeFD, STDERR_FILENO); close(writeFD);
    dispatch_queue_t readerQueue = dispatch_queue_create("dev.mosaic.output", NULL);
    dispatch_async(readerQueue, ^{
        NSMutableData* buffer = [NSMutableData data]; uint8_t chunk[4096]; ssize_t n;
        while ((n = read(readFD, chunk, sizeof(chunk))) > 0) {
            [buffer appendBytes:chunk length:(NSUInteger)n];
            NSRange newlineRange;
            while ((newlineRange = [buffer rangeOfData:[NSData dataWithBytes:"\n" length:1]
                                               options:0 range:NSMakeRange(0, buffer.length)]).location != NSNotFound) {
                NSData* lineData = [buffer subdataWithRange:NSMakeRange(0, newlineRange.location)];
                [buffer replaceBytesInRange:NSMakeRange(0, newlineRange.location + 1) withBytes:NULL length:0];
                if (lineData.length > 0 && outputHandler != nil)
                    outputHandler([[NSString alloc] initWithData:lineData encoding:NSUTF8StringEncoding] ?: @"");
            }
        }
        if (buffer.length > 0 && outputHandler != nil)
            outputHandler([[NSString alloc] initWithData:buffer encoding:NSUTF8StringEncoding] ?: @"");
        close(readFD);
    });
    int exitCode = entry(argc, argv);
    dup2(savedStdout, STDOUT_FILENO); dup2(savedStderr, STDERR_FILENO);
    close(savedStdout); close(savedStderr); dispatch_sync(readerQueue, ^{});
    return exitCode;
}

#if TARGET_OS_IOS
static MOSAICGuestLaunchResult* LaunchWithRunnerExtension(
    MOSAICPreparedGuestBundle* preparedBundle, MOSAICRunnerLease* lease,
    NSDate* startedAt, void (^outputHandler)(NSString* line),
    MOSAICGuestTerminationHandler terminationHandler) {
    MOSAICGuestLaunchResult* result = [[MOSAICGuestLaunchResult alloc] init];
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* groupURL = [fileManager
        containerURLForSecurityApplicationGroupIdentifier:lease.appGroupIdentifier];
    if (groupURL == nil) {
        result.title = @"Runner AOT non disponibile";
        result.message = @"Il contenitore della runner slot non è accessibile.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        RecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSString* requestID = MOSAICRunnerTransportKey(lease.slotIndex, lease.generation);
    NSURL* requestDirectory = [[groupURL URLByAppendingPathComponent:@"MosaicRunner/requests" isDirectory:YES]
        URLByAppendingPathComponent:requestID isDirectory:YES];
    NSURL* responseDirectory = [groupURL URLByAppendingPathComponent:@"MosaicRunner/responses" isDirectory:YES];
    NSURL* outputDirectory = [groupURL URLByAppendingPathComponent:@"MosaicRunner/output" isDirectory:YES];
    NSURL* responseURL = [responseDirectory
        URLByAppendingPathComponent:[requestID stringByAppendingString:@".plist"]];
    NSURL* outputURL = [[outputDirectory URLByAppendingPathComponent:requestID]
        URLByAppendingPathExtension:@"log"];
    NSError* error = nil;
    if (![fileManager createDirectoryAtURL:requestDirectory withIntermediateDirectories:YES attributes:nil error:&error] ||
        ![fileManager createDirectoryAtURL:responseDirectory withIntermediateDirectories:YES attributes:nil error:&error] ||
        ![fileManager createDirectoryAtURL:outputDirectory withIntermediateDirectories:YES attributes:nil error:&error]) {
        result.title = @"Preparazione runner fallita";
        result.message = error.localizedDescription ?: @"Creazione del transport slot fallita.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        RecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSBundle* pluginBundle = EmbeddedRunnerBundle(lease.extensionIdentifier);
    if (pluginBundle == nil || ![pluginBundle.bundleIdentifier isEqualToString:lease.extensionIdentifier]) {
        result.title = @"Runner AOT non installato";
        result.message = [NSString stringWithFormat:@"Runner Slot%lu (%@) non presente nel bundle mobile.",
            (unsigned long)lease.slotIndex, lease.extensionIdentifier];
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        RecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSExtension* extension = [NSExtension extensionWithIdentifier:lease.extensionIdentifier error:&error];
    if (extension == nil) {
        result.title = @"Runner AOT non disponibile";
        result.message = error.localizedDescription ?: @"Impossibile aprire l'estensione della slot.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        RecycleRunnerLease(lease, outputHandler);
        return result;
    }

    NSExtensionItem* item = [[NSExtensionItem alloc] init];
    NSMutableDictionary* requestInfo = [@{
        @"requestID" : requestID,
        @"runnerSlot" : @(lease.slotIndex),
        @"runnerGeneration" : @(lease.generation),
        @"guestBundlePath" : preparedBundle.bundleURL.path,
        @"bundleCacheKey" : preparedBundle.cacheKey,
        @"executableRelativePath" : preparedBundle.executableRelativePath,
    } mutableCopy];
    const char* requestedQtPlatform = getenv("MOSAIC_AUTOTEST_QT_PLATFORM");
    const char* requestedQtStyle = getenv("MOSAIC_AUTOTEST_QT_STYLE");
    NSMutableDictionary* guestEnvironment = [NSMutableDictionary dictionary];
    if (requestedQtPlatform != NULL && requestedQtPlatform[0] != '\0') {
        NSString* platform = [NSString stringWithUTF8String:requestedQtPlatform];
        NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
        if (platform.length > 0 &&
            [platform rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound)
            guestEnvironment[@"QT_QPA_PLATFORM"] = platform;
    }
    if (requestedQtStyle != NULL && requestedQtStyle[0] != '\0') {
        NSString* style = [NSString stringWithUTF8String:requestedQtStyle];
        NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
        if (style.length > 0 &&
            [style rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound)
            guestEnvironment[@"QT_STYLE_OVERRIDE"] = style;
    }
    if (guestEnvironment.count > 0) requestInfo[@"guestEnvironment"] = guestEnvironment;
    item.userInfo = requestInfo;
    NSUUID* request = [extension beginExtensionRequestWithInputItems:@[ item ] error:&error];
    if (request == nil) {
        result.title = @"Avvio runner fallito";
        result.message = error.localizedDescription ?: @"La richiesta NSExtension è fallita.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        RecycleRunnerLease(lease, outputHandler);
        return result;
    }
    result.inputKey = requestID;

    NSDictionary* response = nil;
    NSDictionary* lastProgress = nil;
    NSUInteger outputOffset = 0;
    BOOL sawFatalSignal = NO;
    BOOL startupReady = NO;
    BOOL observed = WaitForEventDrivenRunnerStartup(
        outputURL, outputDirectory, responseURL, responseDirectory,
        preparedBundle.startupGracePeriod, outputHandler,
        &response, &lastProgress, &outputOffset, &sawFatalSignal, &startupReady);

    if (sawFatalSignal && (response == nil || [response[@"state"] isEqualToString:@"progress"])) {
        result.inputKey = requestID;
        result.ran = NO;
        result.title = @"Guest crash rilevato";
        result.message = @"Il runner ha registrato un segnale fatale; l'output è stato acquisito prima della sanitizzazione della slot.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        [fileManager removeItemAtURL:responseURL error:nil];
        [fileManager removeItemAtURL:requestDirectory error:nil];
        RecycleRunnerLease(lease, outputHandler);
        return result;
    }

    if (observed && startupReady && response != nil &&
        [response[@"state"] isEqualToString:@"progress"] &&
        [response[@"phase"] isEqualToString:@"running"]) {
        result.ran = YES;
        result.remainsRunning = YES;
        result.title = @"Guest avviato";
        result.message = [NSString stringWithFormat:
            @"Entry point attivo in Runner Slot%lu generation %llu.",
            (unsigned long)lease.slotIndex, (unsigned long long)lease.generation];
        NSNumber* runnerDuration = response[@"duration"];
        result.duration = runnerDuration != nil ? runnerDuration.doubleValue
            : [[NSDate date] timeIntervalSinceDate:startedAt];
        StartEventDrivenRunnerSupervision(
            outputURL, responseURL, responseDirectory, requestDirectory,
            requestID, outputOffset, lease, startedAt,
            outputHandler, terminationHandler);
        return result;
    }

    if (!observed && response == nil) {
        result.title = @"Runner AOT in attesa";
        result.message = @"La richiesta è partita ma non ha prodotto stato autorevole entro 180 secondi; slot in quarantena.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        QuarantineRunnerLease(lease, outputHandler, @"timeout prima del primo stato runner");
        return result;
    }
    if (response == nil) {
        result.title = @"Runner AOT in attesa";
        result.message = @"La richiesta non ha prodotto uno stato runner leggibile; slot in quarantena.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        QuarantineRunnerLease(lease, outputHandler, @"stato runner illeggibile");
        return result;
    }
    if ([response[@"state"] isEqualToString:@"progress"]) {
        result.title = @"Runner AOT bloccato";
        NSString* phase = lastProgress[@"phase"] ?: @"sconosciuta";
        NSString* detail = lastProgress[@"message"] ?: @"Nessun dettaglio.";
        result.message = [NSString stringWithFormat:
            @"Timeout durante la fase '%@': %@. Slot in quarantena.", phase, detail];
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        QuarantineRunnerLease(lease, outputHandler, @"timeout con richiesta ancora progress");
        return result;
    }

    NSNumber* terminalSlot = response[@"runnerSlot"];
    NSNumber* terminalGeneration = response[@"runnerGeneration"];
    BOOL identityMatches = terminalSlot != nil && terminalGeneration != nil &&
        terminalSlot.unsignedIntegerValue == lease.slotIndex &&
        terminalGeneration.unsignedLongLongValue == lease.generation;
    result.ran = identityMatches && [response[@"state"] isEqualToString:@"completed"];
    result.title = identityMatches ? (response[@"title"] ?: (result.ran ? @"Guest terminato" : @"Avvio guest fallito"))
                                   : @"Risposta runner scartata";
    result.message = identityMatches ? (response[@"message"] ?: @"Risposta runner priva di dettagli.")
                                     : @"Slot/generation della risposta non corrispondono alla lease.";
    NSNumber* runnerDuration = response[@"duration"];
    result.duration = runnerDuration != nil ? runnerDuration.doubleValue
        : [[NSDate date] timeIntervalSinceDate:startedAt];
    [fileManager removeItemAtURL:responseURL error:nil];
    [fileManager removeItemAtURL:requestDirectory error:nil];
    if (identityMatches) RecycleRunnerLease(lease, outputHandler);
    else QuarantineRunnerLease(lease, outputHandler, @"risposta sincrona con identità non valida");
    return result;
}
#endif

MOSAICGuestLaunchResult* MOSAICLaunchGuest(NSString* bundlePath,
                                           NSArray<NSString*>* arguments,
                                           void (^outputHandler)(NSString* line),
                                           MOSAICGuestTerminationHandler terminationHandler) {
    (void)arguments;
    MOSAICGuestLaunchResult* result = [[MOSAICGuestLaunchResult alloc] init];
    NSDate* startedAt = [NSDate date];

    NSError* error = nil;
    NSString* architecture = MOSAICDetectArchitecture(bundlePath);
    if (MOSAICArchitectureIsSupported(architecture)) {
        if (outputHandler != nil) outputHandler(@"Preparazione AOT automatica…");
        NSError* aotError = nil;
        if (!MOSAICBuildAOTImage(bundlePath, &aotError) && outputHandler != nil) {
            outputHandler([NSString stringWithFormat:
                @"AOT non disponibile, continuo con il percorso firmato: %@",
                aotError.localizedDescription ?: @"errore sconosciuto"]);
        }
    }

#if TARGET_OS_IOS
    MOSAICRunnerSlotCoordinator* coordinator = MOSAICRunnerSlotCoordinator.sharedCoordinator;
    MOSAICRunnerLease* lease = [coordinator acquireLeaseForAppKey:GuestLeaseAppKey(bundlePath)
                                                            error:&error];
    if (lease == nil) {
        result.ran = NO;
        result.title = @"Runner isolato non disponibile";
        result.message = error.localizedDescription ?: @"Nessuna runner slot sanitizzata disponibile.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }
    if (outputHandler != nil) outputHandler([NSString stringWithFormat:
        @"Runner Slot%lu generation %llu acquisito (%@).",
        (unsigned long)lease.slotIndex, (unsigned long long)lease.generation,
        lease.extensionIdentifier]);

    NSString* cacheTag = [NSString stringWithFormat:@"slot%lu", (unsigned long)lease.slotIndex];
    NSString* dylibPath = PrepareSignedDylib(bundlePath, lease.extensionIdentifier,
                                             cacheTag, &error);
    if (dylibPath.length == 0) {
        result.ran = NO; result.title = @"Preparazione guest fallita";
        result.message = error.localizedDescription ?: @"Errore sconosciuto";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        RecycleRunnerLease(lease, outputHandler);
        return result;
    }

    MOSAICPreparedGuestBundle* preparedBundle = PrepareSharedGuestBundle(
        bundlePath, dylibPath, lease.appGroupIdentifier, lease.extensionIdentifier,
        outputHandler, &error);
    if (preparedBundle == nil) {
        result.ran = NO; result.title = @"Preparazione bundle guest fallita";
        result.message = error.localizedDescription ?: @"Errore sconosciuto";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        RecycleRunnerLease(lease, outputHandler);
        return result;
    }
    return LaunchWithRunnerExtension(preparedBundle, lease, startedAt,
                                     outputHandler, terminationHandler);
#else
    NSString* dylibPath = PrepareSignedDylib(bundlePath, kLegacyRunnerExtensionIdentifier,
                                             nil, &error);
    if (dylibPath.length == 0) {
        result.ran = NO; result.title = @"Preparazione guest fallita";
        result.message = error.localizedDescription ?: @"Errore sconosciuto";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSData* diagData = [NSData dataWithContentsOfFile:dylibPath options:NSDataReadingMappedIfSafe error:nil];
    uint32_t diagMagic = 0;
    if (diagData.length >= 4) diagMagic = *(const uint32_t*)diagData.bytes;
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
    if (diagData.length >= 16) {
        const uint8_t* b = (const uint8_t*)diagData.bytes;
        fprintf(stderr, "[MOSAIC] first16: %02x %02x %02x %02x | %02x %02x %02x %02x | "
                         "%02x %02x %02x %02x | %02x %02x %02x %02x\n",
                b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
    }
    NSLog(@"[MOSAIC] dlopen target: %@ size=%lu magic=0x%08X mtime=%@",
          dylibPath, (unsigned long)diagData.length, (unsigned)diagMagic,
          diagAttrs[NSFileModificationDate]);

    void* handle = dlopen(dylibPath.fileSystemRepresentation, RTLD_LAZY | RTLD_GLOBAL | RTLD_FIRST);
    if (handle == NULL) {
        result.ran = NO; result.title = @"Avvio guest fallito";
        const char* reason = dlerror();
        result.message = reason != NULL ? [NSString stringWithUTF8String:reason]
                                        : @"dlopen non è riuscito a caricare il guest.";
        NSLog(@"[MOSAIC] dlopen FAILED: %@", result.message);
        fprintf(stderr, "[MOSAIC] dlopen FAILED: %s\n", result.message.UTF8String);
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    int (*entry)(int, char**) = LoadEntrySymbol(handle, dylibPath);
    if (entry == NULL) {
        result.ran = NO; result.title = @"Guest senza entry point";
        result.message = @"Il guest non espone un LC_MAIN valido.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSMutableArray<NSString*>* fullArguments = [NSMutableArray arrayWithObject:dylibPath];
    [fullArguments addObjectsFromArray:arguments ?: @[]];
    const int argc = (int)fullArguments.count;
    char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
    for (int i = 0; i < argc; ++i) argv[i] = (char*)fullArguments[i].fileSystemRepresentation;
    argv[argc] = NULL;
    const int exitCode = RunWithOutputCapture(entry, argc, argv, outputHandler);
    free(argv);
    result.ran = YES; result.title = @"Guest terminato";
    result.message = [NSString stringWithFormat:@"%@ (exit code %d)",
                                                bundlePath.lastPathComponent, exitCode];
    result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
    return result;
#endif
}
