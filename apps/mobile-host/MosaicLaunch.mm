/*
 * Mosaic — guest launch bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: preparation, staging and execution-request transport.
 * Changelog:
 * - 2026-08-27: make AOT preparation part of the launch pipeline.
 * - 2026-08-28: forward an explicit Qt style for device smoke diagnostics.
 */
#import "MosaicLaunch.h"

#import <dlfcn.h>
#import <mach-o/dyld.h>
#import <mach-o/fat.h>
#import <mach-o/loader.h>
#import <sys/stat.h>
#import <TargetConditionals.h>
#import <fcntl.h>
#import <unistd.h>

#import "MosaicCertificate.h"
#import "MosaicMachO.h"
#import "MosaicRuntime.h"
#import "MosaicSigner.h"

static NSString* const kAOTRelativePath = @"Contents/Resources/Mosaic/main.aot";
static NSString* const kDylibRelativePath = @"Contents/Resources/Mosaic/main.dylib";
static NSString* const kDylibCacheVersion = @"19";
static NSString* const kRunnerAppGroup = @"group.dev.mosaic.shared";
static NSString* const kRunnerExtensionName = @"MosaicAOT.appex";
static NSString* const kRunnerExtensionIdentifier = @"dev.mosaic.Mobile.MosaicAOT";
// Bump whenever a compatibility framework gains/changes exported symbols:
// an existing staged Brave bundle must be re-patched before the next dlopen.
static NSString* const kGuestBundleCacheVersion = @"15";

#if TARGET_OS_IOS
// `NSExtension` is a private Foundation facade used by the system itself to
// start an embedded extension on demand. Keep the declaration deliberately
// small so the runner is isolated behind one call site.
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
    if (inputKey.length == 0) {
        return nil;
    }
    NSCharacterSet* allowed = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSMutableString* safe = [NSMutableString stringWithCapacity:inputKey.length];
    for (NSUInteger index = 0; index < inputKey.length; ++index) {
        unichar character = [inputKey characterAtIndex:index];
        if ([allowed characterIsMember:character]) {
            [safe appendFormat:@"%C", character];
        }
    }
    return safe.length == inputKey.length ? safe : nil;
}

BOOL MOSAICSendGuestInputEvent(NSString* inputKey, NSDictionary<NSString*, id>* event) {
#if TARGET_OS_IOS
    NSString* safeKey = MosaicSafeInputKey(inputKey);
    if (safeKey.length == 0 || ![event isKindOfClass:NSDictionary.class]) {
        return NO;
    }
    NSURL* groupURL = [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:kRunnerAppGroup];
    if (groupURL == nil) {
        return NO;
    }
    NSURL* directoryURL = [groupURL URLByAppendingPathComponent:kRunnerInputDirectory
                                                       isDirectory:YES];
    if (![NSFileManager.defaultManager createDirectoryAtURL:directoryURL
                               withIntermediateDirectories:YES
                                                attributes:nil error:nil]) {
        return NO;
    }
    // Add a monotonic sequence for diagnostics and future state deduplication.
    NSMutableDictionary* payload = [event mutableCopy];
    static dispatch_once_t lockOnce;
    dispatch_once(&lockOnce, ^{
        MosaicInputWriteLock = [[NSObject alloc] init];
    });
    @synchronized(MosaicInputWriteLock) {
        payload[@"seq"] = @(++MosaicInputSequence);
    }
    NSError* error = nil;
    NSData* data = [NSJSONSerialization dataWithJSONObject:payload options:0 error:&error];
    if (data == nil || error != nil) {
        return NO;
    }
    NSMutableData* line = [data mutableCopy];
    const uint8_t newline = '\n';
    [line appendBytes:&newline length:1];
    NSURL* inputURL = [directoryURL URLByAppendingPathComponent:
        [safeKey stringByAppendingPathExtension:@"jsonl"]];
    int fd = open(inputURL.fileSystemRepresentation, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) {
        return NO;
    }
    ssize_t written = 0;
    @synchronized(MosaicInputWriteLock) {
        const uint8_t* bytes = (const uint8_t*)line.bytes;
        const ssize_t length = (ssize_t)line.length;
        while (written < length) {
            ssize_t count = write(fd, bytes + written, (size_t)(length - written));
            if (count <= 0) {
                break;
            }
            written += count;
        }
    }
    close(fd);
    return written == (ssize_t)line.length;
#else
    (void)inputKey;
    (void)event;
    return NO;
#endif
}

static NSString* GuestExecutablePath(NSString* bundlePath) {
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:
        [bundlePath stringByAppendingPathComponent:@"Contents/Info.plist"]];
    NSString* executable = info[@"CFBundleExecutable"];
    if (executable.length == 0) {
        return nil;
    }
    return [bundlePath stringByAppendingPathComponent:
        [@"Contents/MacOS" stringByAppendingPathComponent:executable]];
}

static NSData* GuestExecutableSlice(NSString* bundlePath, NSError** error) {
    NSString* executablePath = GuestExecutablePath(bundlePath);
    NSData* file = executablePath != nil
        ? [NSData dataWithContentsOfFile:executablePath
                                options:NSDataReadingMappedIfSafe error:error]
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
    if (magic == MH_MAGIC_64) {
        return file;
    }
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
    const uint32_t count = swapped ? CFSwapInt32BigToHost(header->nfat_arch)
                                   : header->nfat_arch;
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
        uint32_t cpuType = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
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
        if (cpuType != CPU_TYPE_ARM64) {
            continue;
        }
        if (offset > file.length || size > file.length - offset) {
            break;
        }
        return [file subdataWithRange:NSMakeRange((NSUInteger)offset, (NSUInteger)size)];
    }
    if (error != nullptr) {
        *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:6 userInfo:@{
            NSLocalizedDescriptionKey : @"Il bundle non contiene una slice ARM64."
        }];
    }
    return nil;
}

// MH_NO_DYNAMIC_ACCESS (0x400) would make dyld refuse to dlopen the image.
static const uint32_t kMHNoDynamicAccess = 0x00000400;

/// Validates a previously signed main.dylib so stale/corrupt caches (e.g. from
/// older app versions) are regenerated instead of reused.
static BOOL CachedDylibUsable(NSString* dylibPath, NSString* versionPath) {
    NSString* cachedVersion = [NSString stringWithContentsOfFile:versionPath
                                                        encoding:NSUTF8StringEncoding
                                                           error:nil];
    if (![cachedVersion isEqualToString:kDylibCacheVersion]) {
        return NO;
    }
    NSData* data = [NSData dataWithContentsOfFile:dylibPath options:NSDataReadingMappedIfSafe
                                            error:nil];
    if (data.length < 32) {
        return NO;
    }
    const struct mach_header_64* header =
        (const struct mach_header_64*)data.bytes;
    if (header->magic != MH_MAGIC_64) {
        return NO;
    }
    if (header->filetype != MH_DYLIB) {
        return NO;
    }
    if ((header->flags & kMHNoDynamicAccess) != 0 ||
        header->sizeofcmds > data.length - sizeof(*header)) {
        return NO;
    }

    const uint8_t* cursor = (const uint8_t*)data.bytes + sizeof(*header);
    const uint8_t* commandsEnd = cursor + header->sizeofcmds;
    BOOL hasValidInstallName = NO;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        if ((size_t)(commandsEnd - cursor) < sizeof(struct load_command)) {
            return NO;
        }
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmdsize < sizeof(struct load_command) ||
            command->cmdsize > (uint32_t)(commandsEnd - cursor)) {
            return NO;
        }
        if (command->cmd == LC_ID_DYLIB) {
            if (command->cmdsize < sizeof(struct dylib_command)) {
                return NO;
            }
            const struct dylib_command* dylib = (const struct dylib_command*)cursor;
            const uint32_t nameOffset = dylib->dylib.name.offset;
            if (nameOffset >= command->cmdsize ||
                memchr(cursor + nameOffset, '\0', command->cmdsize - nameOffset) == nullptr) {
                return NO;
            }
            hasValidInstallName = YES;
        }
        cursor += command->cmdsize;
    }
    return cursor == commandsEnd && hasValidInstallName;
}

static BOOL PrepareSignedDylib(NSString* bundlePath, NSError** error) {
    NSString* aotPath = [bundlePath stringByAppendingPathComponent:kAOTRelativePath];
    NSString* dylibPath = [bundlePath stringByAppendingPathComponent:kDylibRelativePath];
    NSString* versionPath = [dylibPath stringByAppendingString:@".version"];
    NSFileManager* fileManager = NSFileManager.defaultManager;

    if ([fileManager fileExistsAtPath:dylibPath] &&
        CachedDylibUsable(dylibPath, versionPath)) {
        NSString* executablePath = GuestExecutablePath(bundlePath);
        NSDictionary* aotAttributes = [fileManager attributesOfItemAtPath:aotPath error:nil];
        NSDictionary* executableAttributes =
            [fileManager attributesOfItemAtPath:executablePath error:nil];
        NSDictionary* dylibAttributes = [fileManager attributesOfItemAtPath:dylibPath error:nil];
        NSDate* aotDate = aotAttributes[NSFileModificationDate] ?: [NSDate distantPast];
        NSDate* executableDate = executableAttributes[NSFileModificationDate] ?:
            [NSDate distantPast];
        NSDate* dylibDate = dylibAttributes[NSFileModificationDate] ?: [NSDate distantFuture];
        if ([dylibDate compare:aotDate] != NSOrderedAscending &&
            [dylibDate compare:executableDate] != NSOrderedAscending) {
            return YES;  // Up to date.
        }
    }

    NSError* innerError = nil;
    NSData* machO = GuestExecutableSlice(bundlePath, &innerError);
    if (machO == nil) {
        if (error != nullptr) {
            *error = innerError;
        }
        return NO;
    }
    NSData* patched = MOSAICPatchGuestMachO(machO, @"main.dylib", &innerError);
    if (patched == nil) {
        if (error != nullptr) {
            *error = innerError;
        }
        return NO;
    }

    NSError* identityError = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&identityError);
    if (identity == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:1 userInfo:@{
                NSLocalizedDescriptionKey :
                    [NSString stringWithFormat:
                        @"Nessun certificato di firma disponibile. %@",
                        identityError.localizedDescription]
            }];
        }
        return NO;
    }

    // The guest is loaded inside MosaicRunner, so its CodeDirectory and
    // entitlement application identifier must describe that extension rather
    // than the original macOS bundle.
    NSData* signedImage = MOSAICSignGuestMachO(
        patched, identity, kRunnerExtensionIdentifier, &innerError);
    if (signedImage == nil) {
        if (error != nullptr) {
            *error = innerError;
        }
        return NO;
    }

    // Atomic write (fresh inode) so iOS does not reuse a stale code-signature
    // cache entry for the old file.
    NSString* directory = [dylibPath stringByDeletingLastPathComponent];
    [fileManager createDirectoryAtPath:directory withIntermediateDirectories:YES
                            attributes:nil error:nil];
    NSString* temporaryPath =
        [directory stringByAppendingPathComponent:
            [NSString stringWithFormat:@"main.dylib.%@.tmp", NSUUID.UUID.UUIDString]];
    if (![signedImage writeToFile:temporaryPath atomically:YES]) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:2 userInfo:@{
                NSLocalizedDescriptionKey : @"Impossibile scrivere il guest firmato."
            }];
        }
        return NO;
    }
    [fileManager removeItemAtPath:dylibPath error:nil];
    [fileManager removeItemAtPath:versionPath error:nil];
    if (![fileManager moveItemAtPath:temporaryPath toPath:dylibPath error:&innerError]) {
        if (error != nullptr) {
            *error = innerError;
        }
        return NO;
    }
    if (![kDylibCacheVersion writeToFile:versionPath atomically:YES
                                encoding:NSUTF8StringEncoding error:&innerError]) {
        [fileManager removeItemAtPath:dylibPath error:nil];
        if (error != nullptr) {
            *error = innerError;
        }
        return NO;
    }
    return YES;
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

/// Returns a thin ARM64 slice for a Mach-O file. Non-Mach-O resources and
/// images for another architecture simply return nil: callers use this while
/// walking an arbitrary application bundle.
static NSData* OptionalARM64MachOSlice(NSString* path) {
    NSData* file = [NSData dataWithContentsOfFile:path
                                         options:NSDataReadingMappedIfSafe error:nil];
    if (file.length < sizeof(struct mach_header_64)) {
        return nil;
    }
    const uint8_t* bytes = (const uint8_t*)file.bytes;
    const uint32_t magic = *(const uint32_t*)bytes;
    if (magic == MH_MAGIC_64) {
        const struct mach_header_64* header = (const struct mach_header_64*)bytes;
        return header->cputype == CPU_TYPE_ARM64 ? file : nil;
    }
    if (magic != FAT_MAGIC && magic != FAT_CIGAM &&
        magic != FAT_MAGIC_64 && magic != FAT_CIGAM_64) {
        return nil;
    }

    const BOOL swapped = magic == FAT_CIGAM || magic == FAT_CIGAM_64;
    const BOOL wide = magic == FAT_MAGIC_64 || magic == FAT_CIGAM_64;
    const struct fat_header* header = (const struct fat_header*)bytes;
    const uint32_t count = swapped ? CFSwapInt32BigToHost(header->nfat_arch)
                                   : header->nfat_arch;
    const uint64_t tableSize = sizeof(struct fat_header) +
        (uint64_t)count * (wide ? sizeof(struct fat_arch_64) : sizeof(struct fat_arch));
    if (count == 0 || count > 64 || tableSize > file.length) {
        return nil;
    }
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t cpuType = 0;
        uint64_t offset = 0;
        uint64_t size = 0;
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
        if (cpuType == CPU_TYPE_ARM64 && offset <= file.length &&
            size <= file.length - offset) {
            return [file subdataWithRange:NSMakeRange((NSUInteger)offset, (NSUInteger)size)];
        }
    }
    return nil;
}

static NSString* SafeCacheComponent(NSString* value) {
    NSCharacterSet* allowed = [NSCharacterSet
        characterSetWithCharactersInString:
            @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSArray<NSString*>* pieces = [value componentsSeparatedByCharactersInSet:
        allowed.invertedSet];
    NSString* safe = [pieces componentsJoinedByString:@"_"];
    return safe.length > 0 ? safe : @"guest";
}

static NSString* GuestBundleCacheKey(NSString* bundlePath) {
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:
        [bundlePath stringByAppendingPathComponent:@"Contents/Info.plist"]] ?: @{};
    NSString* executablePath = GuestExecutablePath(bundlePath);
    NSDictionary* attributes = [NSFileManager.defaultManager
        attributesOfItemAtPath:executablePath error:nil] ?: @{};
    unsigned long long size = [attributes[NSFileSize] unsignedLongLongValue];
    long long modified = (long long)[attributes[NSFileModificationDate] timeIntervalSince1970];
    NSString* raw = [NSString stringWithFormat:@"%@-%@-%@-%llu-%lld-v%@",
        info[@"CFBundleIdentifier"] ?: bundlePath.lastPathComponent,
        info[@"CFBundleShortVersionString"] ?: @"0",
        info[@"CFBundleVersion"] ?: @"0", size, modified, kGuestBundleCacheVersion];
    return SafeCacheComponent(raw);
}

static BOOL ReplaceFileAtomically(NSData* data, NSString* path,
                                  NSNumber* permissions, NSError** error) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSString* temporary = [[path stringByDeletingLastPathComponent]
        stringByAppendingPathComponent:[NSString stringWithFormat:@".%@.%@.tmp",
            path.lastPathComponent, NSUUID.UUID.UUIDString]];
    if (![data writeToFile:temporary options:0 error:error]) {
        return NO;
    }
    if (permissions != nil) {
        [fileManager setAttributes:@{NSFilePosixPermissions : permissions}
                      ofItemAtPath:temporary error:nil];
    }
    [fileManager removeItemAtPath:path error:nil];
    if (![fileManager moveItemAtPath:temporary toPath:path error:error]) {
        [fileManager removeItemAtPath:temporary error:nil];
        return NO;
    }
    return YES;
}

/// Builds an APFS-friendly persistent copy of the complete guest bundle in the
/// App Group. The launcher is replaced with the already signed AOT image;
/// dylibs/frameworks are platform-patched and signed once, then reused.
static MOSAICPreparedGuestBundle* PrepareSharedGuestBundle(
    NSString* bundlePath, NSString* signedMainPath,
    void (^outputHandler)(NSString* line), NSError** error) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* groupURL = [fileManager
        containerURLForSecurityApplicationGroupIdentifier:kRunnerAppGroup];
    if (groupURL == nil) {
        if (error != nullptr) {
            *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:20 userInfo:@{
                NSLocalizedDescriptionKey : @"Il contenitore condiviso AOT non è accessibile."
            }];
        }
        return nil;
    }

    NSString* cacheKey = GuestBundleCacheKey(bundlePath);
    NSURL* cacheRoot = [[groupURL URLByAppendingPathComponent:@"MosaicRunner/bundles"
                                                   isDirectory:YES]
        URLByAppendingPathComponent:cacheKey isDirectory:YES];
    NSURL* cachedBundle = [cacheRoot URLByAppendingPathComponent:@"Guest.app"
                                                      isDirectory:YES];
    NSURL* marker = [cacheRoot URLByAppendingPathComponent:@"ready.version"];
    NSString* readyVersion = [NSString stringWithContentsOfURL:marker
                                                       encoding:NSUTF8StringEncoding
                                                          error:nil];
    NSString* executableName = GuestExecutablePath(bundlePath).lastPathComponent;
    NSString* executableRelative = [@"Contents/MacOS"
        stringByAppendingPathComponent:executableName ?: @"MosaicGuest"];
    if ([readyVersion isEqualToString:kGuestBundleCacheVersion] &&
        [fileManager fileExistsAtPath:
            [cachedBundle.path stringByAppendingPathComponent:executableRelative]]) {
        MOSAICPreparedGuestBundle* prepared = [[MOSAICPreparedGuestBundle alloc] init];
        prepared.bundleURL = cachedBundle;
        prepared.cacheKey = cacheKey;
        prepared.executableRelativePath = executableRelative;
        prepared.startupGracePeriod = [fileManager fileExistsAtPath:
            [cachedBundle.path stringByAppendingPathComponent:@"Contents/Frameworks"]]
            ? 5.0 : 0.5;
        return prepared;
    }

    if (outputHandler != nil) {
        outputHandler(@"Prima preparazione del bundle completo (framework e risorse)…");
    }
    NSURL* bundlesRoot = [cacheRoot URLByDeletingLastPathComponent];
    if (![fileManager createDirectoryAtURL:bundlesRoot withIntermediateDirectories:YES
                                attributes:nil error:error]) {
        return nil;
    }
    NSURL* temporaryRoot = [bundlesRoot URLByAppendingPathComponent:
        [NSString stringWithFormat:@".%@.%@.tmp", cacheKey, NSUUID.UUID.UUIDString]
                                                    isDirectory:YES];
    NSURL* temporaryBundle = [temporaryRoot URLByAppendingPathComponent:@"Guest.app"
                                                             isDirectory:YES];
    [fileManager removeItemAtURL:temporaryRoot error:nil];
    if (![fileManager createDirectoryAtURL:temporaryRoot withIntermediateDirectories:YES
                                attributes:nil error:error] ||
        ![fileManager copyItemAtURL:[NSURL fileURLWithPath:bundlePath]
                              toURL:temporaryBundle error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    NSString* stagedMain = [temporaryBundle.path
        stringByAppendingPathComponent:executableRelative];
    NSDictionary* mainAttributes = [fileManager attributesOfItemAtPath:stagedMain error:nil];
    [fileManager removeItemAtPath:stagedMain error:nil];
    if (![fileManager copyItemAtPath:signedMainPath toPath:stagedMain error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }
    [fileManager setAttributes:@{NSFilePosixPermissions :
        mainAttributes[NSFilePosixPermissions] ?: @0755} ofItemAtPath:stagedMain error:nil];

    NSError* identityError = nil;
    MOSAICSigningIdentity* identity = MOSAICLoadIdentityForGuests(&identityError);
    if (identity == nil) {
        if (error != nullptr) {
            *error = identityError;
        }
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    NSDirectoryEnumerator<NSURL*>* enumerator = [fileManager
        enumeratorAtURL:temporaryBundle
 includingPropertiesForKeys:@[ NSURLIsRegularFileKey, NSURLIsSymbolicLinkKey ]
                    options:NSDirectoryEnumerationSkipsHiddenFiles
               errorHandler:^BOOL(NSURL* url, NSError* enumerationError) {
        if (error != nullptr && *error == nil) {
            *error = enumerationError;
        }
        return NO;
    }];
    NSUInteger signedDependencyCount = 0;
    for (NSURL* fileURL in enumerator) {
        @autoreleasepool {
            NSString* relative = [fileURL.path substringFromIndex:
                MIN(fileURL.path.length, temporaryBundle.path.length + 1)];
            if ([relative isEqualToString:executableRelative] ||
                [relative hasPrefix:@"Contents/Resources/Mosaic/"]) {
                continue;
            }
            NSNumber* regular = nil;
            NSNumber* symbolic = nil;
            [fileURL getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];
            [fileURL getResourceValue:&symbolic forKey:NSURLIsSymbolicLinkKey error:nil];
            if (!regular.boolValue || symbolic.boolValue) {
                continue;
            }
            NSData* image = OptionalARM64MachOSlice(fileURL.path);
            if (image == nil) {
                continue;
            }
            MOSAICMachOInfo* info = MOSAICParseMachO(image, nil);
            if (info == nil || (info.filetype != MH_EXECUTE &&
                                info.filetype != MH_DYLIB &&
                                info.filetype != MH_BUNDLE)) {
                continue;
            }
            const BOOL executableHandoffImage = info.filetype == MH_EXECUTE;
            NSError* patchError = nil;
            NSString* imageName = executableHandoffImage
                ? [NSString stringWithFormat:@"guest-%@.dylib", relative.lastPathComponent]
                : @"";
            NSData* patched = executableHandoffImage
                ? MOSAICPatchGuestMachO(image, imageName, &patchError)
                : MOSAICPatchGuestDylib(image, &patchError);
            image = nil;  // release the mapped/original bytes before signing a large framework.
            NSData* signedImage = patched != nil ? MOSAICSignGuestMachO(
                patched, identity, kRunnerExtensionIdentifier, &patchError) : nil;
            patched = nil;
            if (signedImage == nil && executableHandoffImage) {
                // Optional helper programs may use a Mach-O layout that cannot
                // be converted safely. Leave those files untouched; an
                // attempted execve will report a structured load failure.
                if (outputHandler != nil) {
                    outputHandler([NSString stringWithFormat:
                        @"SDK/AOT: helper non preparabile %@ (%@)",
                        relative.lastPathComponent,
                        patchError.localizedDescription ?: @"layout non supportato"]);
                }
                continue;
            }
            NSDictionary* attributes = [fileManager attributesOfItemAtPath:fileURL.path
                                                                       error:nil];
            if (signedImage == nil || !ReplaceFileAtomically(
                    signedImage, fileURL.path, attributes[NSFilePosixPermissions], &patchError)) {
                if (error != nullptr) {
                    *error = [NSError errorWithDomain:@"dev.mosaic.launch" code:21 userInfo:@{
                        NSLocalizedDescriptionKey : [NSString stringWithFormat:
                            @"Preparazione di %@ fallita: %@", relative,
                            patchError.localizedDescription ?: @"errore sconosciuto"]
                    }];
                }
                [fileManager removeItemAtURL:temporaryRoot error:nil];
                return nil;
            }
            ++signedDependencyCount;
            if (outputHandler != nil) {
                outputHandler([NSString stringWithFormat:@"SDK/AOT: preparato %@",
                    relative.lastPathComponent]);
            }
        }
    }
    if (error != nullptr && *error != nil) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }

    if (![kGuestBundleCacheVersion writeToURL:
            [temporaryRoot URLByAppendingPathComponent:@"ready.version"]
                                      atomically:YES encoding:NSUTF8StringEncoding error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }
    [fileManager removeItemAtURL:cacheRoot error:nil];
    if (![fileManager moveItemAtURL:temporaryRoot toURL:cacheRoot error:error]) {
        [fileManager removeItemAtURL:temporaryRoot error:nil];
        return nil;
    }
    if (outputHandler != nil) {
        outputHandler([NSString stringWithFormat:
            @"Bundle AOT pronto: %lu dipendenze native firmate.",
            (unsigned long)signedDependencyCount]);
    }

    MOSAICPreparedGuestBundle* prepared = [[MOSAICPreparedGuestBundle alloc] init];
    prepared.bundleURL = cachedBundle;
    prepared.cacheKey = cacheKey;
    prepared.executableRelativePath = executableRelative;
    prepared.startupGracePeriod = [fileManager fileExistsAtPath:
        [cachedBundle.path stringByAppendingPathComponent:@"Contents/Frameworks"]]
        ? 5.0 : 0.5;
    return prepared;
}
#endif

static uint64_t GuestEntryOffset(void* imageHeader) {
    const struct mach_header_64* header = (const struct mach_header_64*)imageHeader;
    if (header->magic != MH_MAGIC_64) {
        return 0;
    }
    const uint8_t* cursor = (const uint8_t*)imageHeader + sizeof(struct mach_header_64);
    for (uint32_t i = 0; i < header->ncmds; ++i) {
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmd == LC_MAIN) {
            const struct entry_point_command* entry =
                (const struct entry_point_command*)cursor;
            return entry->entryoff;
        }
        cursor += command->cmdsize;
    }
    return 0;
}

static int (*LoadEntrySymbol(void* handle, NSString* dylibPath))(int, char**) {
    // Prefer a dlsym'able entry when the guest exports main; otherwise fall
    // back to the LC_MAIN entry offset.
    int (*symbolEntry)(int, char**) = (int (*)(int, char**))dlsym(handle, "main");
    if (symbolEntry != NULL) {
        return symbolEntry;
    }
    NSString* canonicalTarget = dylibPath.stringByStandardizingPath;
    for (uint32_t index = 0; index < _dyld_image_count(); ++index) {
        const char* imageName = _dyld_get_image_name(index);
        if (imageName == NULL) {
            continue;
        }
        NSString* candidate = [[NSString stringWithUTF8String:imageName]
            stringByStandardizingPath];
        if (![candidate isEqualToString:canonicalTarget]) {
            continue;
        }
        const struct mach_header* header = _dyld_get_image_header(index);
        uint64_t entryOffset = GuestEntryOffset((void*)header);
        if (entryOffset != 0) {
            return (int (*)(int, char**))((const uint8_t*)header + entryOffset);
        }
    }
    return NULL;
}

/// Redirects the guest's stdout/stderr to a pipe and reads it back, invoking
/// `outputHandler` with each line. The guest runs in-process, so this is the
/// only way to surface its output without a separate process.
static int RunWithOutputCapture(int (*entry)(int, char**), int argc, char** argv,
                                void (^outputHandler)(NSString* line)) {
    int fds[2];
    if (pipe(fds) != 0) {
        return entry(argc, argv);
    }
    const int readFD = fds[0];
    const int writeFD = fds[1];

    // Save the original descriptors so we can restore them afterwards (the host
    // app keeps using stdout/stderr for its own logging).
    const int savedStdout = dup(STDOUT_FILENO);
    const int savedStderr = dup(STDERR_FILENO);
    dup2(writeFD, STDOUT_FILENO);
    dup2(writeFD, STDERR_FILENO);
    close(writeFD);

    // Reader thread: drains the pipe while the guest runs.
    dispatch_queue_t readerQueue = dispatch_queue_create("dev.mosaic.output", NULL);
    dispatch_async(readerQueue, ^{
        NSMutableData* buffer = [NSMutableData data];
        uint8_t chunk[4096];
        ssize_t n;
        while ((n = read(readFD, chunk, sizeof(chunk))) > 0) {
            [buffer appendBytes:chunk length:(NSUInteger)n];
            // Emit complete lines as they arrive.
            NSRange newlineRange;
            while ((newlineRange = [buffer rangeOfData:[NSData dataWithBytes:"\n"
                                                                     length:1]
                                               options:0
                                                 range:NSMakeRange(0, buffer.length)])
                       .location != NSNotFound) {
                NSData* lineData = [buffer subdataWithRange:NSMakeRange(0, newlineRange.location)];
                [buffer replaceBytesInRange:NSMakeRange(0, newlineRange.location + 1)
                                  withBytes:NULL length:0];
                if (lineData.length > 0 && outputHandler != nil) {
                    outputHandler([[NSString alloc] initWithData:lineData
                                                       encoding:NSUTF8StringEncoding] ?:
                                  @"");
                }
            }
        }
        // Flush any trailing data without a newline.
        if (buffer.length > 0 && outputHandler != nil) {
            outputHandler([[NSString alloc] initWithData:buffer
                                               encoding:NSUTF8StringEncoding] ?: @"");
        }
        close(readFD);
    });

    int exitCode = entry(argc, argv);

    // Restore the original stdout/stderr.
    dup2(savedStdout, STDOUT_FILENO);
    dup2(savedStderr, STDERR_FILENO);
    close(savedStdout);
    close(savedStderr);
    // Wait for the reader to drain everything the guest wrote.
    dispatch_sync(readerQueue, ^{});
    return exitCode;
}

#if TARGET_OS_IOS
static MOSAICGuestLaunchResult* LaunchWithRunnerExtension(
    MOSAICPreparedGuestBundle* preparedBundle, NSDate* startedAt,
    void (^outputHandler)(NSString* line),
    MOSAICGuestTerminationHandler terminationHandler) {
    MOSAICGuestLaunchResult* result = [[MOSAICGuestLaunchResult alloc] init];
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* groupURL = [fileManager
        containerURLForSecurityApplicationGroupIdentifier:kRunnerAppGroup];
    if (groupURL == nil) {
        result.title = @"Runner AOT non disponibile";
        result.message = @"Il contenitore condiviso di Mosaic non è accessibile.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSString* requestID = NSUUID.UUID.UUIDString;
    NSURL* requestDirectory = [[groupURL URLByAppendingPathComponent:@"MosaicRunner/requests"
                                                         isDirectory:YES]
        URLByAppendingPathComponent:requestID isDirectory:YES];
    NSURL* responseDirectory = [groupURL URLByAppendingPathComponent:@"MosaicRunner/responses"
                                                       isDirectory:YES];
    NSURL* responseURL = [responseDirectory
        URLByAppendingPathComponent:[requestID stringByAppendingString:@".plist"]];
    NSURL* outputURL = [[[groupURL URLByAppendingPathComponent:@"MosaicRunner/output"
                                                   isDirectory:YES]
        URLByAppendingPathComponent:requestID]
        URLByAppendingPathExtension:@"log"];
    NSError* error = nil;
    if (![fileManager createDirectoryAtURL:requestDirectory
                withIntermediateDirectories:YES attributes:nil error:&error] ||
        ![fileManager createDirectoryAtURL:responseDirectory
                withIntermediateDirectories:YES attributes:nil error:&error]) {
        result.title = @"Preparazione runner fallita";
        result.message = error.localizedDescription ?: @"Copia del guest non riuscita.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSString* pluginPath = [NSBundle.mainBundle.builtInPlugInsPath
        stringByAppendingPathComponent:kRunnerExtensionName];
    NSBundle* pluginBundle = [NSBundle bundleWithPath:pluginPath];
    NSString* extensionIdentifier = pluginBundle.bundleIdentifier;
    if (extensionIdentifier.length == 0) {
        result.title = @"Runner AOT non installato";
        result.message = @"MosaicRunner.appex non è presente nel bundle mobile.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSExtension* extension = [NSExtension extensionWithIdentifier:extensionIdentifier
                                                            error:&error];
    if (extension == nil) {
        result.title = @"Runner AOT non disponibile";
        result.message = error.localizedDescription ?: @"Impossibile aprire l'estensione.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSExtensionItem* item = [[NSExtensionItem alloc] init];
    NSMutableDictionary* requestInfo = [@{
        @"requestID" : requestID,
        @"guestBundlePath" : preparedBundle.bundleURL.path,
        @"bundleCacheKey" : preparedBundle.cacheKey,
        @"executableRelativePath" : preparedBundle.executableRelativePath,
    } mutableCopy];
    // The device smoke harness can compare Qt platform backends without
    // changing the imported bundle. Forward only the explicitly supported
    // diagnostic variables; arbitrary host environment values must never
    // cross into an untrusted guest request.
    const char* requestedQtPlatform = getenv("MOSAIC_AUTOTEST_QT_PLATFORM");
    const char* requestedQtStyle = getenv("MOSAIC_AUTOTEST_QT_STYLE");
    NSMutableDictionary* guestEnvironment = [NSMutableDictionary dictionary];
    if (requestedQtPlatform != NULL && requestedQtPlatform[0] != '\0') {
        NSString* platform = [NSString stringWithUTF8String:requestedQtPlatform];
        NSCharacterSet* allowed = [NSCharacterSet
            characterSetWithCharactersInString:@"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
        if (platform.length > 0 &&
            [platform rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound) {
            guestEnvironment[@"QT_QPA_PLATFORM"] = platform;
        }
    }
    if (requestedQtStyle != NULL && requestedQtStyle[0] != '\0') {
        NSString* style = [NSString stringWithUTF8String:requestedQtStyle];
        NSCharacterSet* allowed = [NSCharacterSet
            characterSetWithCharactersInString:@"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
        if (style.length > 0 &&
            [style rangeOfCharacterFromSet:allowed.invertedSet].location == NSNotFound) {
            guestEnvironment[@"QT_STYLE_OVERRIDE"] = style;
        }
    }
    if (guestEnvironment.count > 0) {
        requestInfo[@"guestEnvironment"] = guestEnvironment;
    }
    item.userInfo = requestInfo;
    NSUUID* request = [extension beginExtensionRequestWithInputItems:@[ item ]
                                                               error:&error];
    if (request == nil) {
        result.title = @"Avvio runner fallito";
        result.message = error.localizedDescription ?: @"La richiesta NSExtension è fallita.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }
    result.inputKey = requestID;

    // A first complex-app launch may clone hundreds of MB into the extension's
    // executable container. It is cached afterwards; allow that one-time stage
    // to complete instead of reporting the old misleading 20-second timeout.
    NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:180.0];
    NSDictionary* response = nil;
    NSDictionary* lastProgress = nil;
    NSString* lastPhase = nil;
    NSDate* runningSince = nil;
    NSUInteger outputOffset = 0;
    BOOL sawFatalSignal = NO;
    while ([deadline timeIntervalSinceNow] > 0.0) {
        NSData* output = [NSData dataWithContentsOfURL:outputURL];
        if (output.length > outputOffset) {
            NSData* delta = [output subdataWithRange:
                NSMakeRange(outputOffset, output.length - outputOffset)];
            outputOffset = output.length;
            NSString* text = [[NSString alloc] initWithData:delta
                                                   encoding:NSUTF8StringEncoding];
            if ([text rangeOfString:@"[MosaicRunner] guest fatal signal:"].location != NSNotFound) {
                sawFatalSignal = YES;
            }
            if (outputHandler != nil && text.length > 0) {
                outputHandler([text stringByTrimmingCharactersInSet:
                    NSCharacterSet.newlineCharacterSet]);
            }
        }
        response = [NSDictionary dictionaryWithContentsOfURL:responseURL];
        if (sawFatalSignal &&
            (response == nil || [response[@"state"] isEqualToString:@"progress"])) {
            result.inputKey = requestID;
            result.ran = NO;
            result.title = @"Guest crash rilevato";
            result.message = @"Il runner ha registrato un segnale fatale prima della risposta finale; il log persistente contiene la diagnosi.";
            result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
            [fileManager removeItemAtURL:responseURL error:nil];
            [fileManager removeItemAtURL:requestDirectory error:nil];
            return result;
        }
        if (response != nil) {
            NSString* state = response[@"state"];
            if (![state isEqualToString:@"progress"]) {
                break;
            }
            lastProgress = response;
            NSString* phase = response[@"phase"];
            if (![phase isEqualToString:lastPhase]) {
                lastPhase = phase;
                if (![phase isEqualToString:@"running"] && outputHandler != nil &&
                    [response[@"message"] length] > 0) {
                    outputHandler(response[@"message"]);
                }
            }
            // A GUI guest normally keeps its main loop alive indefinitely.
            // Reaching the entry point is therefore a successful launch, not
            // a condition that should leave the host spinner waiting for exit.
            if ([phase isEqualToString:@"running"]) {
                if (runningSince == nil) {
                    runningSince = [NSDate date];
                }
                if (-[runningSince timeIntervalSinceNow] >=
                    preparedBundle.startupGracePeriod) {
                    result.ran = YES;
                    result.remainsRunning = YES;
                    result.title = @"Guest avviato";
                    result.message = @"Entry point attivo nel runner AOT (event loop in esecuzione).";
                    NSNumber* runnerDuration = response[@"duration"];
                    result.duration = runnerDuration != nil
                        ? runnerDuration.doubleValue
                        : [[NSDate date] timeIntervalSinceDate:startedAt];
                    // La console continua a vivere dopo il lancio: guest come
                    // Chromium inizializzano per secondi e pubblicano la UI
                    // (__MOSAIC_UI__) solo dopo l'avvio. Dai in pasto a un tail
                    // in background l'output del runner finché il guest non
                    // termina (il runner scrive la risposta finale); poi
                    // ripulisci i file di richiesta.
                    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
                        NSFileHandle* tail = [NSFileHandle fileHandleForReadingFromURL:
                            outputURL error:nil];
                        if (tail != nil && outputOffset > 0) {
                            @try {
                                [tail seekToFileOffset:outputOffset];
                            } @catch (__unused NSException* exception) {
                                [tail closeFile];
                                tail = nil;
                            }
                        }
                        NSDate* streamDeadline =
                            [NSDate dateWithTimeIntervalSinceNow:6.0 * 3600.0];
                        NSDate* lastGrowth = [NSDate date];
                        while ([streamDeadline timeIntervalSinceNow] > 0.0) {
                            NSData* delta = tail != nil ? [tail readDataToEndOfFile] : nil;
                            if (delta.length > 0) {
                                lastGrowth = [NSDate date];
                                NSString* text = [[NSString alloc] initWithData:delta
                                                                       encoding:NSUTF8StringEncoding];
                                if (outputHandler != nil && text.length > 0) {
                                    outputHandler([text stringByTrimmingCharactersInSet:
                                        NSCharacterSet.newlineCharacterSet]);
                                }
                            }
                            NSDictionary* state =
                                [NSDictionary dictionaryWithContentsOfURL:responseURL];
                            if (state != nil &&
                                ![state[@"state"] isEqualToString:@"progress"]) {
                                MOSAICGuestLaunchResult* terminal =
                                    [[MOSAICGuestLaunchResult alloc] init];
                                terminal.inputKey = requestID;
                                terminal.ran = [state[@"state"] isEqualToString:@"completed"];
                                terminal.title = state[@"title"] ?: @"Guest terminato";
                                terminal.message = state[@"message"] ?: @"";
                                terminal.duration = [state[@"duration"] doubleValue];
                                if (outputHandler != nil) {
                                    NSString* title = terminal.title;
                                    NSString* message = terminal.message;
                                    outputHandler([NSString stringWithFormat:
                                        @"[MosaicRunner] stato finale: %@%@",
                                        title,
                                        message.length > 0 ? [NSString stringWithFormat:@" — %@", message] : @""]);
                                }
                                if (terminationHandler != nil) {
                                    terminationHandler(terminal);
                                }
                                break;  // guest terminato: runner concluso
                            }
                            // Il runner scrive un heartbeat ogni 5 s finché il
                            // guest è vivo. Nessuna crescita per 20 s mentre lo
                            // stato è ancora "progress" => il processo è morto
                            // (crash o exit brusco) senza risposta finale.
                            if (-[lastGrowth timeIntervalSinceNow] > 20.0) {
                                if (outputHandler != nil) {
                                    // Le morti per SIGKILL (jetsam memoria /
                                    // watchdog del sistema) non lasciano né
                                    // backtrace né risposta: gli heartbeat
                                    // nel log riportano la memoria disponibile
                                    // residua e la vivacità del main thread,
                                    // che permettono di distinguere i casi.
                                    outputHandler(@"[MosaicRunner] heartbeat perso: il processo guest è terminato in modo anomalo (crash, exit brusco o terminazione da parte del sistema).");
                                    outputHandler(@"[MosaicRunner] Log del runner conservato per analisi post-mortem.");
                                }
                                MOSAICGuestLaunchResult* terminal =
                                    [[MOSAICGuestLaunchResult alloc] init];
                                terminal.inputKey = requestID;
                                terminal.ran = NO;
                                terminal.remainsRunning = NO;
                                terminal.title = @"Guest crash rilevato";
                                terminal.message = @"Il runner è terminato senza una risposta finale; il log persistente contiene l'ultima telemetria disponibile.";
                                terminal.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
                                if (terminationHandler != nil) {
                                    terminationHandler(terminal);
                                }
                                break;
                            }
                            [NSThread sleepForTimeInterval:0.25];
                        }
                        [tail closeFile];
                        [fileManager removeItemAtURL:responseURL error:nil];
                        [fileManager removeItemAtURL:requestDirectory error:nil];
                        // Keep the output log in the shared container. It is
                        // the only post-mortem evidence when dyld or jetsam
                        // terminates a complex guest after the host has already
                        // reported the initial running phase.
                    });
                    return result;
                }
            }
        }
        [NSThread sleepForTimeInterval:0.05];
    }
    if (response == nil) {
        result.title = @"Runner AOT in attesa";
        result.message = @"L'estensione non ha iniziato la richiesta entro 180 secondi.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        if (terminationHandler != nil) {
            terminationHandler(result);
        }
        return result;
    }
    if ([response[@"state"] isEqualToString:@"progress"]) {
        result.title = @"Runner AOT bloccato";
        NSString* phase = lastProgress[@"phase"] ?: @"sconosciuta";
        NSString* detail = lastProgress[@"message"] ?: @"Nessun dettaglio.";
        result.message = [NSString stringWithFormat:
            @"Timeout durante la fase '%@': %@", phase, detail];
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        if (terminationHandler != nil) {
            terminationHandler(result);
        }
        return result;
    }

    result.ran = [response[@"state"] isEqualToString:@"completed"];
    result.title = response[@"title"] ?: (result.ran ? @"Guest terminato"
                                                       : @"Avvio guest fallito");
    result.message = response[@"message"] ?: @"Risposta runner priva di dettagli.";
    NSNumber* runnerDuration = response[@"duration"];
    result.duration = runnerDuration != nil
        ? runnerDuration.doubleValue
        : [[NSDate date] timeIntervalSinceDate:startedAt];
    [fileManager removeItemAtURL:responseURL error:nil];
    [fileManager removeItemAtURL:requestDirectory error:nil];
    // Do not delete the runner log here: Brave may fail after the initial
    // response and the log is needed to diagnose missing SDK/surface support.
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
    if (!PrepareSignedDylib(bundlePath, &error)) {
        result.ran = NO;
        result.title = @"Preparazione guest fallita";
        result.message = error.localizedDescription ?: @"Errore sconosciuto";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSString* dylibPath = [bundlePath stringByAppendingPathComponent:kDylibRelativePath];

#if TARGET_OS_IOS
    // A normal app sandbox cannot map newly added executable files, even when
    // their Apple signature is valid. An NSExtension process has a dedicated
    // executable-mapping container. Preserve the complete .app layout there:
    // Chromium discovers its framework and resources relative to argv[0].
    MOSAICPreparedGuestBundle* preparedBundle = PrepareSharedGuestBundle(
        bundlePath, dylibPath, outputHandler, &error);
    if (preparedBundle == nil) {
        result.ran = NO;
        result.title = @"Preparazione bundle guest fallita";
        result.message = error.localizedDescription ?: @"Errore sconosciuto";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }
    return LaunchWithRunnerExtension(preparedBundle, startedAt, outputHandler,
                                     terminationHandler);
#endif

    // Diagnostic logging: dump the exact file state dyld will read, so failures
    // like "not a mach-o" can be matched against the on-disk bytes.
    NSData* diagData = [NSData dataWithContentsOfFile:dylibPath options:NSDataReadingMappedIfSafe
                                                error:nil];
    uint32_t diagMagic = 0;
    if (diagData.length >= 4) {
        const uint32_t* w = (const uint32_t*)diagData.bytes;
        diagMagic = w[0];
    }
    NSDictionary* diagAttrs = [NSFileManager.defaultManager attributesOfItemAtPath:dylibPath error:nil];
    NSString* appSupport = [NSFileManager.defaultManager
        URLForDirectory:NSApplicationSupportDirectory
               inDomain:NSUserDomainMask
      appropriateForURL:nil create:NO error:nil].path;
    // fprintf(stderr) is captured by `devicectl device process launch --console`
    // (NSLog goes to the unified log, which we cannot read from the Mac).
    NSString* mtimeString = [diagAttrs[NSFileModificationDate] description];
    fprintf(stderr, "[MOSAIC] dlopen target: %s size=%lu magic=0x%08X mtime=%s\n",
            dylibPath.fileSystemRepresentation, (unsigned long)diagData.length,
            (unsigned)diagMagic, mtimeString.UTF8String);
    fprintf(stderr, "[MOSAIC] home=%s container=%s\n",
            NSHomeDirectory().UTF8String, appSupport.UTF8String);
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

    void* handle = dlopen(dylibPath.fileSystemRepresentation,
                          RTLD_LAZY | RTLD_GLOBAL | RTLD_FIRST);
    if (handle == NULL) {
        result.ran = NO;
        result.title = @"Avvio guest fallito";
        const char* reason = dlerror();
        result.message = reason != NULL
            ? [NSString stringWithUTF8String:reason]
            : @"dlopen non è riuscito a caricare il guest.";
        NSLog(@"[MOSAIC] dlopen FAILED: %@", result.message);
        fprintf(stderr, "[MOSAIC] dlopen FAILED: %s\n", result.message.UTF8String);
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    int (*entry)(int, char**) = LoadEntrySymbol(handle, dylibPath);
    if (entry == NULL) {
        result.ran = NO;
        result.title = @"Guest senza entry point";
        result.message = @"Il guest non espone un LC_MAIN valido.";
        result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
        return result;
    }

    NSMutableArray<NSString*>* fullArguments =
        [NSMutableArray arrayWithObject:dylibPath];
    [fullArguments addObjectsFromArray:arguments ?: @[]];
    const int argc = (int)fullArguments.count;
    char** argv = (char**)calloc((size_t)argc + 1, sizeof(char*));
    for (int i = 0; i < argc; ++i) {
        argv[i] = (char*)fullArguments[i].fileSystemRepresentation;
    }
    argv[argc] = NULL;

    const int exitCode = RunWithOutputCapture(entry, argc, argv, outputHandler);
    free(argv);

    result.ran = YES;
    result.title = @"Guest terminato";
    result.message = [NSString stringWithFormat:@"%@ (exit code %d)",
                                                bundlePath.lastPathComponent, exitCode];
    result.duration = [[NSDate date] timeIntervalSinceDate:startedAt];
    return result;
}
