/*
 * Mosaic — application library.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: safe import, persistence and lifecycle metadata for Apple guest bundles.
 * Changelog:
 * - 2026-09-02: accept PKG and XIP application containers without executing installer scripts.
 * - 2026-08-29: make shared VFS storage authoritative for Applications and AppData.
 * - 2026-08-27: accept DMG sources through the disk-image backend and report progress.
 * - 2026-08-28: classify unsupported executable architectures before grouping apps.
 */
#import "MosaicLibrary.h"
#import "MosaicCompactStorage.h"

#import "MosaicDiskImage.h"
#import "MosaicPackage.h"
#import "MosaicRuntime.h"
#import "MosaicXIP.h"
#import "MosaicZip.h"
#import "../../../../src/platform/ios/MosaicSharedVFSStorage.h"
#import "MosaicLocalization.h"

#include <filesystem>
#include <string>

#include <mosaic/process/ApplicationBundle.h>
#include <mosaic/process/ApplicationContainer.h>
#if defined(MOSAIC_WITH_ANDROID_RUNTIME)
#include <mosaic/android/AndroidLaunch.h>
#endif

NS_ASSUME_NONNULL_BEGIN

static NSString* const kAOTRelativePath = @"Contents/Resources/Mosaic/main.aot";

/// URL of a macOS guest's AOT image. Native mobile guests intentionally do not
/// synthesize this artifact: their ARM64 executable is prepared directly for a
/// runner slot by the normal launch pipeline.
static NSString* AOTImagePathForBundle(NSString* bundlePath) {
    return [bundlePath stringByAppendingPathComponent:kAOTRelativePath];
}

static NSError* MOSAICLibraryError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.library"
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message ?: @"Errore libreria."}];
}

static NSString* MOSAICStringFromStd(const std::string& value) {
    return value.empty() ? @"" : [NSString stringWithUTF8String:value.c_str()];
}

static BOOL MOSAICRelativeExecutablePath(const mosaic::process::ApplicationInfo& application,
                                         NSString** output,
                                         NSError** error) {
    std::error_code pathError;
    const std::filesystem::path root(application.bundlePath);
    const std::filesystem::path executable(application.executablePath);
    const std::filesystem::path relative = std::filesystem::relative(executable, root, pathError);
    if (pathError || relative.empty() || relative.is_absolute()) {
        if (error != nullptr) {
            *error = MOSAICLibraryError(3, @"Impossibile risolvere l'eseguibile nel bundle selezionato.");
        }
        return NO;
    }
    for (const auto& component : relative) {
        if (component == "..") {
            if (error != nullptr) {
                *error = MOSAICLibraryError(3, @"L'eseguibile principale risolve fuori dal bundle.");
            }
            return NO;
        }
    }
    NSString* value = MOSAICStringFromStd(relative.generic_string());
    if (value.length == 0) {
        if (error != nullptr) *error = MOSAICLibraryError(3, @"Percorso eseguibile non valido.");
        return NO;
    }
    if (output != nullptr) *output = value;
    return YES;
}

static BOOL MOSAICInspectAppleBundle(NSURL* bundleURL,
                                     NSDictionary** infoDictionary,
                                     NSString** executableRelativePath,
                                     MOSAICGuestKind* guestKind,
                                     NSError** error) {
    mosaic::process::ApplicationInfo application;
    const auto status = mosaic::process::ApplicationBundle().inspect(
        std::string(bundleURL.path.fileSystemRepresentation), application);
    if (!status) {
        if (error != nullptr) {
            NSString* reason = [NSString stringWithUTF8String:status.message.c_str()];
            *error = MOSAICLibraryError(2, reason.length > 0
                ? reason
                : @"Il bundle non contiene metadati o un eseguibile Apple validi.");
        }
        return NO;
    }

    NSString* relativeExecutable = nil;
    if (!MOSAICRelativeExecutablePath(application, &relativeExecutable, error)) return NO;

    NSString* plistPath = MOSAICStringFromStd(application.infoPlistPath);
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfFile:plistPath];
    if (![info isKindOfClass:NSDictionary.class]) {
        if (error != nullptr) *error = MOSAICLibraryError(2, @"Info.plist non è leggibile.");
        return NO;
    }

    if (infoDictionary != nullptr) *infoDictionary = info;
    if (executableRelativePath != nullptr) *executableRelativePath = relativeExecutable;
    if (guestKind != nullptr) {
        *guestKind = application.isNativeMobileApplication()
            ? MOSAICGuestKindUIKit : MOSAICGuestKindMacOS;
    }
    return YES;
}

static MOSAICMobileDeviceFamily MOSAICDeviceFamiliesFromInfo(NSDictionary* info,
                                                             MOSAICGuestKind kind) {
    if (kind != MOSAICGuestKindUIKit) return MOSAICMobileDeviceFamilyNone;
    NSArray* rawFamilies = [info[@"UIDeviceFamily"] isKindOfClass:NSArray.class]
        ? info[@"UIDeviceFamily"] : nil;
    MOSAICMobileDeviceFamily families = MOSAICMobileDeviceFamilyNone;
    for (id value in rawFamilies) {
        NSInteger family = [value respondsToSelector:@selector(integerValue)] ? [value integerValue] : 0;
        if (family == 1) families |= MOSAICMobileDeviceFamilyIPhone;
        if (family == 2) families |= MOSAICMobileDeviceFamilyIPad;
    }
    // Older or hand-built bundles may omit UIDeviceFamily. Let the runtime
    // attempt the native path rather than rejecting an otherwise valid ARM64 app.
    if (families == MOSAICMobileDeviceFamilyNone) {
        families = MOSAICMobileDeviceFamilyIPhone | MOSAICMobileDeviceFamilyIPad;
    }
    return families;
}

/// Data model ------------------------------------------------------------------

@implementation MOSAICLibraryEntry

- (NSTimeInterval)averageExecutionTime {
    if (self.launchCount <= 0) {
        return 0.0;
    }
    return self.totalExecutionTime / (NSTimeInterval)self.launchCount;
}

- (nullable NSURL*)bundleURL {
    if (_bundleURL) {
        return _bundleURL;
    }
    return [MOSAICLibraryManager.sharedManager bundleURLForEntry:self];
}

- (BOOL)isNativeMobileApplication {
    return self.guestKind == MOSAICGuestKindUIKit;
}

- (BOOL)isAndroidApplication {
    return self.guestKind == MOSAICGuestKindAndroid;
}

- (NSString*)platformLabel {
    if (self.androidApplication) return @"Android";
    if (!self.nativeMobileApplication) return @"macOS";
    BOOL iphone = (self.mobileDeviceFamilies & MOSAICMobileDeviceFamilyIPhone) != 0;
    BOOL ipad = (self.mobileDeviceFamilies & MOSAICMobileDeviceFamilyIPad) != 0;
    if (ipad && !iphone) return @"iPadOS";
    if (iphone && !ipad) return @"iOS";
    return @"iOS / iPadOS";
}

@end

/// Icon helpers ----------------------------------------------------------------

@implementation MOSAICLibraryEntry (Icons)

- (nullable NSURL*)ICNSURL {
    if (self.nativeMobileApplication || self.androidApplication) return nil;
    NSURL* resources = [self.bundleURL URLByAppendingPathComponent:@"Contents/Resources"];
    NSArray<NSURL*>* files = [NSFileManager.defaultManager
        contentsOfDirectoryAtURL:resources
        includingPropertiesForKeys:nil
                           options:0
                             error:nil];
    for (NSURL* file in files) {
        if ([file.pathExtension.lowercaseString isEqualToString:@"icns"]) {
            return file;
        }
    }
    return nil;
}

@end

/// The ICNS container is a sequence of chunks; each chunk holds a PNG payload
/// for a specific pixel size (ic10 = 1024px, ic09 = 512px, ic08 = 256px, …).
/// Chunks appear in the file in increasing size order, so we must decode every
/// payload and keep the largest, otherwise we'd always end up with the tiny
/// 16/32px icons and a blurry grid.
@implementation MOSAICLibraryEntry (IconParsing)

+ (nullable UIImage*)imageFromICNSData:(NSData*)data {
    if (data.length < 8) {
        return nil;
    }
    const uint8_t* bytes = (const uint8_t*)data.bytes;
    if (bytes[0] != 'i' || bytes[1] != 'c' || bytes[2] != 'n' || bytes[3] != 's') {
        return nil;
    }
    static const char* const kPNGChunkTypes[] = {
        "ic10", "ic14", "ic13", "ic09", "ic12", "ic08",
        "icp6", "ic07", "ic11", "icp5", "icp4",
    };
    NSUInteger offset = 8;
    UIImage* best = nil;
    CGFloat bestPixels = 0;
    while (offset + 8 <= data.length) {
        uint32_t chunkLength = CFSwapInt32BigToHost(*(uint32_t*)(bytes + offset + 4));
        if (chunkLength < 8 || offset + chunkLength > data.length) {
            break;
        }
        for (size_t i = 0; i < sizeof(kPNGChunkTypes) / sizeof(kPNGChunkTypes[0]); ++i) {
            if (memcmp(bytes + offset, kPNGChunkTypes[i], 4) == 0) {
                NSData* payload = [data subdataWithRange:NSMakeRange(offset + 8, chunkLength - 8)];
                UIImage* image = [UIImage imageWithData:payload];
                if (image != nil) {
                    CGFloat pixels = image.size.width * image.size.height;
                    if (pixels > bestPixels) {
                        best = image;
                        bestPixels = pixels;
                    }
                }
                break;
            }
        }
        offset += chunkLength;
    }
    return best;
}

@end

/// Library manager -------------------------------------------------------------

@interface MOSAICLibraryManager ()
@property(nonatomic, strong) NSMutableArray<MOSAICLibraryEntry*>* apps;
@property(nonatomic, strong) NSCache<NSString*, UIImage*>* iconCache;
- (MOSAICLibraryEntry*)importDiskImageAtURL:(NSURL*)url error:(NSError**)error;
- (MOSAICLibraryEntry*)importDiskImageAtURL:(NSURL*)url
                                    progress:(MOSAICDiskImageProgressHandler _Nullable)progress
                                       error:(NSError**)error;
- (MOSAICLibraryEntry*)importPackageAtURL:(NSURL*)url
                                  progress:(MOSAICPackageProgressHandler _Nullable)progress
                                     error:(NSError**)error;
- (MOSAICLibraryEntry*)importXIPAtURL:(NSURL*)url
                              progress:(MOSAICXIPProgressHandler _Nullable)progress
                                 error:(NSError**)error;
- (MOSAICLibraryEntry*)importAndroidPackageAtURL:(NSURL*)url error:(NSError**)error;
@end

@implementation MOSAICLibraryManager

+ (instancetype)sharedManager {
    static MOSAICLibraryManager* manager;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        manager = [[MOSAICLibraryManager alloc] init];
        NSError* migrationError = nil;
        (void)MOSAICMigrateLegacyVFSIfNeeded(manager.documentsDirectory, &migrationError);
        if (migrationError != nil) {
            NSLog(@"[MosaicVFS] legacy migration unavailable: %@", migrationError.localizedDescription);
        }
        [manager reload];
    });
    return manager;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        _apps = [NSMutableArray array];
        _iconCache = [[NSCache alloc] init];
        _iconCache.countLimit = 64;
    }
    return self;
}

#pragma mark - Directories

- (NSURL*)documentsDirectory {
    return [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory
                                                inDomains:NSUserDomainMask]
        .firstObject;
}

static NSURL* MOSAICWritableApplicationsDirectory(NSURL* documentsDirectory) {
    NSFileManager* fileManager = NSFileManager.defaultManager;
    NSURL* preferred = [documentsDirectory URLByAppendingPathComponent:@"Applications"
                                                               isDirectory:YES];
    BOOL isDirectory = NO;
    if (![fileManager fileExistsAtPath:preferred.path isDirectory:&isDirectory]) {
        NSError* createError = nil;
        [fileManager createDirectoryAtURL:preferred
               withIntermediateDirectories:YES
                                attributes:nil
                                     error:&createError];
        isDirectory = [fileManager fileExistsAtPath:preferred.path isDirectory:&isDirectory]
            && isDirectory;
    }
    if (isDirectory && [fileManager isWritableFileAtPath:preferred.path]) {
        return preferred;
    }

    NSURL* recovery = [documentsDirectory URLByAppendingPathComponent:@"MosaicApplications"
                                                              isDirectory:YES];
    [fileManager createDirectoryAtURL:recovery
          withIntermediateDirectories:YES
                           attributes:nil
                                error:nil];
    return recovery;
}

static BOOL MOSAICMaterializeProviderItem(NSURL* sourceURL,
                                          NSURL* destinationURL,
                                          NSError** error) {
    NSFileCoordinator* coordinator = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
    __block BOOL copied = NO;
    __block NSError* copyError = nil;
    NSError* coordinationError = nil;
    [coordinator coordinateReadingItemAtURL:sourceURL
                                    options:NSFileCoordinatorReadingWithoutChanges
                                      error:&coordinationError
                                 byAccessor:^(NSURL* coordinatedURL) {
        copied = [NSFileManager.defaultManager copyItemAtURL:coordinatedURL
                                                       toURL:destinationURL
                                                       error:&copyError];
    }];
    if (copied) return YES;

    [NSFileManager.defaultManager removeItemAtURL:destinationURL error:nil];
    NSError* directCopyError = nil;
    if ([NSFileManager.defaultManager copyItemAtURL:sourceURL
                                               toURL:destinationURL
                                               error:&directCopyError]) {
        return YES;
    }
    if (error != nullptr) *error = directCopyError ?: copyError ?: coordinationError;
    return NO;
}

- (NSURL*)applicationsDirectory {
    NSError* layoutError = nil;
    if (MOSAICEnsureSharedVFSLayout(&layoutError)) {
        NSURL* shared = MOSAICSharedVFSApplicationsURL();
        if (shared != nil && [NSFileManager.defaultManager isWritableFileAtPath:shared.path]) {
            return shared;
        }
    }
    return MOSAICWritableApplicationsDirectory(self.documentsDirectory);
}

- (NSURL*)indexURL {
    return [self.applicationsDirectory URLByAppendingPathComponent:@".library.json"];
}

- (NSURL*)bundleURLForEntry:(MOSAICLibraryEntry*)entry {
    return [self.applicationsDirectory URLByAppendingPathComponent:entry.relativePath];
}

- (nullable MOSAICLibraryEntry*)entryForBundlePath:(NSString*)bundlePath {
    if (bundlePath.length == 0) return nil;
    NSString* target = [NSURL fileURLWithPath:bundlePath].URLByResolvingSymlinksInPath.URLByStandardizingPath.path;
    for (MOSAICLibraryEntry* entry in self.apps) {
        NSString* candidate = [self bundleURLForEntry:entry].URLByResolvingSymlinksInPath.URLByStandardizingPath.path;
        if ([candidate isEqualToString:target]) return entry;
    }
    return nil;
}

- (NSURL*)appDataDirectoryForEntry:(MOSAICLibraryEntry*)entry create:(BOOL)create {
    NSURL* root = nil;
    if (MOSAICEnsureSharedVFSLayout(nil)) root = MOSAICSharedVFSAppDataURL();
    if (root == nil) {
        root = [self.documentsDirectory URLByAppendingPathComponent:@"AppData" isDirectory:YES];
    }
    NSURL* directory = [root URLByAppendingPathComponent:entry.entryID isDirectory:YES];
    if (create) {
        [NSFileManager.defaultManager createDirectoryAtURL:directory
                               withIntermediateDirectories:YES
                                                attributes:nil
                                                     error:nil];
    }
    return directory;
}

- (BOOL)resetAppDataForEntry:(MOSAICLibraryEntry*)entry error:(NSError**)error {
    NSURL* directory = [self appDataDirectoryForEntry:entry create:NO];
    if (![NSFileManager.defaultManager fileExistsAtPath:directory.path]) return YES;
    if (![NSFileManager.defaultManager removeItemAtURL:directory error:error]) return NO;
    return [self appDataDirectoryForEntry:entry create:YES] != nil;
}

- (BOOL)isAOTReady:(MOSAICLibraryEntry*)entry {
    // This legacy readiness API is consumed by launch/detail surfaces that
    // historically only knew the macOS AOT path. A native mobile app requires
    // no AOT artifact, so it is already preparation-ready for those callers.
    if (entry.nativeMobileApplication || entry.androidApplication) return YES;
    NSString* aotPath = AOTImagePathForBundle([self bundleURLForEntry:entry].path);
    return [NSFileManager.defaultManager fileExistsAtPath:aotPath];
}

- (MOSAICCompatibilityState)compatibilityStateForEntry:(MOSAICLibraryEntry*)entry {
    NSURL* bundleURL = [self bundleURLForEntry:entry];
    BOOL isDirectory = NO;
    BOOL exists = [NSFileManager.defaultManager fileExistsAtPath:bundleURL.path
                                                     isDirectory:&isDirectory];
    if (!exists || !isDirectory || entry.executablePath.length == 0) {
        return MOSAICCompatibilityStateUnsupported;
    }
    if (entry.androidApplication) {
        NSURL* apk = [bundleURL URLByAppendingPathComponent:entry.executablePath isDirectory:NO];
        if (![NSFileManager.defaultManager isReadableFileAtPath:apk.path]) {
            return MOSAICCompatibilityStateUnsupported;
        }
#if defined(MOSAIC_WITH_ANDROID_RUNTIME)
        return MOSAICCompatibilityStateExperimental;
#else
        return MOSAICCompatibilityStateUnsupported;
#endif
    }
    if (!MOSAICArchitectureIsSupported(MOSAICDetectArchitecture(bundleURL.path))) {
        return MOSAICCompatibilityStateUnsupported;
    }
    if (entry.nativeMobileApplication) {
        return MOSAICCompatibilityStateReady;
    }
    if ([self isAOTReady:entry]) {
        return MOSAICCompatibilityStateReady;
    }
    return MOSAICCompatibilityStatePreparationRequired;
}

#pragma mark - Persistence

- (NSDateFormatter*)isoFormatter {
    NSDateFormatter* formatter = [[NSDateFormatter alloc] init];
    formatter.dateFormat = @"yyyy-MM-dd'T'HH:mm:ss'Z'";
    formatter.timeZone = [NSTimeZone timeZoneWithAbbreviation:@"UTC"];
    formatter.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    return formatter;
}

- (void)reload {
    NSData* data = [NSData dataWithContentsOfFile:self.indexURL.path];
    if (!data) return;
    NSError* parseError = nil;
    NSArray* json = [NSJSONSerialization JSONObjectWithData:data options:0 error:&parseError];
    if (![json isKindOfClass:[NSArray class]]) return;

    NSDateFormatter* formatter = [self isoFormatter];
    [_apps removeAllObjects];
    NSMutableSet<NSString*>* seenRelativePaths = [NSMutableSet set];
    BOOL removedDuplicates = NO;
    for (NSDictionary* item in json) {
        if (![item isKindOfClass:[NSDictionary class]]) continue;
        MOSAICLibraryEntry* entry = [[MOSAICLibraryEntry alloc] init];
        entry.entryID = item[@"id"];
        entry.name = item[@"name"];
        entry.bundleIdentifier = item[@"bundleIdentifier"];
        entry.version = item[@"version"];
        entry.executablePath = item[@"executablePath"];
        entry.relativePath = item[@"relativePath"];
        entry.importedAt = [formatter dateFromString:item[@"importedAt"]];
        entry.lastLaunchAt = [formatter dateFromString:item[@"lastLaunchAt"]];
        entry.guestKind = item[@"guestKind"] != nil
            ? (MOSAICGuestKind)[item[@"guestKind"] integerValue]
            : MOSAICGuestKindMacOS;
        entry.mobileDeviceFamilies = item[@"mobileDeviceFamilies"] != nil
            ? (MOSAICMobileDeviceFamily)[item[@"mobileDeviceFamilies"] unsignedIntegerValue]
            : MOSAICMobileDeviceFamilyNone;
        entry.launchCount = [item[@"launchCount"] integerValue];
        entry.totalExecutionTime = [item[@"totalExecutionTime"] doubleValue];
        entry.orderIndex = [item[@"orderIndex"] integerValue];
        if (entry.entryID && entry.name && entry.relativePath &&
            ![seenRelativePaths containsObject:entry.relativePath]) {
            [seenRelativePaths addObject:entry.relativePath];
            [_apps addObject:entry];
        } else if (entry.relativePath != nil &&
                   [seenRelativePaths containsObject:entry.relativePath]) {
            removedDuplicates = YES;
        }
    }
    if (removedDuplicates) [self save];
}

- (void)save {
    NSDateFormatter* formatter = [self isoFormatter];
    NSMutableArray* json = [NSMutableArray array];
    for (MOSAICLibraryEntry* entry in _apps) {
        NSMutableDictionary* item = [NSMutableDictionary dictionary];
        item[@"id"] = entry.entryID;
        item[@"name"] = entry.name;
        if (entry.bundleIdentifier) item[@"bundleIdentifier"] = entry.bundleIdentifier;
        if (entry.version) item[@"version"] = entry.version;
        item[@"executablePath"] = entry.executablePath;
        item[@"relativePath"] = entry.relativePath;
        item[@"guestKind"] = @(entry.guestKind);
        item[@"mobileDeviceFamilies"] = @(entry.mobileDeviceFamilies);
        item[@"importedAt"] = [formatter stringFromDate:entry.importedAt];
        if (entry.lastLaunchAt) item[@"lastLaunchAt"] = [formatter stringFromDate:entry.lastLaunchAt];
        item[@"launchCount"] = @(entry.launchCount);
        item[@"totalExecutionTime"] = @(entry.totalExecutionTime);
        item[@"orderIndex"] = @(entry.orderIndex);
        [json addObject:item];
    }
    NSError* writeError = nil;
    NSData* data = [NSJSONSerialization dataWithJSONObject:json
                                                   options:NSJSONWritingPrettyPrinted
                                                     error:&writeError];
    if (!data || writeError) return;
    [NSFileManager.defaultManager createDirectoryAtURL:self.applicationsDirectory
                           withIntermediateDirectories:YES
                                            attributes:nil
                                                 error:nil];
    [data writeToFile:self.indexURL.path options:NSDataWritingAtomic error:nil];
}

#pragma mark - Import

- (NSArray<MOSAICLibraryEntry*>*)importBundlesAtURLs:(NSArray<NSURL*>*)urls
                                              errors:(NSArray<NSError*>* _Nullable * _Nullable)errors {
    return [self importBundlesAtURLs:urls errors:errors progress:nil];
}

- (NSArray<MOSAICLibraryEntry*>*)importBundlesAtURLs:(NSArray<NSURL*>*)urls
                                              errors:(NSArray<NSError*>* _Nullable * _Nullable)errors
                                            progress:(MOSAICLibraryImportProgressHandler _Nullable)progress {
    NSMutableArray<MOSAICLibraryEntry*>* imported = [NSMutableArray array];
    NSMutableArray<NSError*>* failures = [NSMutableArray array];
    NSUInteger itemIndex = 0;
    for (NSURL* url in urls) {
        if (progress) progress(itemIndex, urls.count, 0.0);
        NSError* error = nil;
        NSString* extension = url.pathExtension.lowercaseString;
        BOOL isAndroidPackage = [extension isEqualToString:@"apk"];
        BOOL isArchive = [extension isEqualToString:@"zip"] || [extension isEqualToString:@"ipa"];
        BOOL isDiskImage = [extension isEqualToString:@"dmg"];
        BOOL isPackage = [extension isEqualToString:@"pkg"];
        BOOL isXIP = [extension isEqualToString:@"xip"];
        MOSAICLibraryEntry* entry = nil;
        if (isAndroidPackage) {
            entry = [self importAndroidPackageAtURL:url error:&error];
        } else if (isArchive) {
            entry = [self importArchiveAtURL:url error:&error];
        } else if (isDiskImage) {
            entry = [self importDiskImageAtURL:url
                                      progress:^(double fraction) {
                if (progress) progress(itemIndex, urls.count, fraction);
            }
                                         error:&error];
        } else if (isPackage) {
            entry = [self importPackageAtURL:url
                                    progress:^(double fraction) {
                if (progress) progress(itemIndex, urls.count, fraction);
            }
                                       error:&error];
        } else if (isXIP) {
            entry = [self importXIPAtURL:url
                                progress:^(double fraction) {
                if (progress) progress(itemIndex, urls.count, fraction);
            }
                                   error:&error];
        } else {
            entry = [self importAppBundleAtURL:url error:&error];
        }
        if (progress) progress(itemIndex + 1, urls.count, 1.0);
        if (entry) {
            [imported addObject:entry];
        } else {
            [failures addObject:error ?: [NSError errorWithDomain:@"dev.mosaic.library"
                                                             code:1
                                                         userInfo:@{
                NSLocalizedDescriptionKey : MOSAICL(@"library.core.unknown_error_during_import")
            }]];
        }
        itemIndex += 1;
    }
    if (imported.count > 0) [self save];
    if (errors != nullptr) *errors = [failures copy];
    return [imported copy];
}

- (MOSAICLibraryEntry*)importAppBundleAtURL:(NSURL*)url error:(NSError**)error {
    BOOL scoped = [url startAccessingSecurityScopedResource];
    NSURL* temporaryRoot = nil;
    @try {
        NSString* bundleName = url.lastPathComponent.length > 0 ? url.lastPathComponent : @"Guest.app";
        if (![bundleName.pathExtension.lowercaseString isEqualToString:@"app"]) {
            if (error != nullptr) *error = MOSAICLibraryError(2, @"L'elemento selezionato non è un bundle .app.");
            return nil;
        }
        temporaryRoot = [NSURL fileURLWithPath:
            [NSTemporaryDirectory() stringByAppendingPathComponent:
                [@"MosaicBundle-" stringByAppendingString:NSUUID.UUID.UUIDString]]
            isDirectory:YES];
        if (![NSFileManager.defaultManager createDirectoryAtURL:temporaryRoot
                                      withIntermediateDirectories:YES
                                                       attributes:nil
                                                            error:error]) {
            return nil;
        }
        NSURL* stagedBundle = [temporaryRoot URLByAppendingPathComponent:bundleName isDirectory:YES];
        NSError* materializeError = nil;
        if (!MOSAICMaterializeProviderItem(url, stagedBundle, &materializeError)) {
            if (error != nullptr) {
                *error = materializeError ?: [NSError errorWithDomain:@"dev.mosaic.library"
                                                                    code:6
                                                                userInfo:@{
                    NSLocalizedDescriptionKey :
                        MOSAICL(@"library.core.the_files_provider_did_not_allow_reading_the_app")
                }];
            }
            return nil;
        }

        NSDictionary* info = nil;
        NSString* executableRelative = nil;
        MOSAICGuestKind guestKind = MOSAICGuestKindMacOS;
if (!MOSAICInspectAppleBundle(stagedBundle,
                                      &info,
                                      &executableRelative,
                                      &guestKind,
                                      error)) {
            return nil;
        }

        NSURL* applicationsDirectory = self.applicationsDirectory;
        NSError* directoryError = nil;
        if (![NSFileManager.defaultManager createDirectoryAtURL:applicationsDirectory
                                      withIntermediateDirectories:YES
                                                       attributes:nil
                                                            error:&directoryError] ||
            ![NSFileManager.defaultManager isWritableFileAtPath:applicationsDirectory.path]) {
            if (error != nullptr) {
                *error = directoryError ?: [NSError errorWithDomain:@"dev.mosaic.library"
                                                                   code:7
                                                               userInfo:@{
                    NSLocalizedDescriptionKey :
                        MOSAICL(@"library.core.the_application_storage_directory_is_not_writabl")
                }];
            }
            return nil;
        }

        NSURL* destination = [applicationsDirectory URLByAppendingPathComponent:bundleName isDirectory:YES];
        NSURL* backup = nil;
        if ([NSFileManager.defaultManager fileExistsAtPath:destination.path]) {
            backup = [applicationsDirectory URLByAppendingPathComponent:
                [NSString stringWithFormat:@".%@.%@.backup", bundleName, NSUUID.UUID.UUIDString]
                                                               isDirectory:YES];
            NSError* backupError = nil;
            if (![NSFileManager.defaultManager moveItemAtURL:destination toURL:backup error:&backupError]) {
                if (error != nullptr) *error = backupError;
                return nil;
            }
        }

        MOSAICCompactStorage* compactStorage = MOSAICCompactStorage.sharedStorage;
        if (backup != nil) {
            NSError* indexError = nil;
            if (![compactStorage indexBundleAtURL:backup
                                  applicationsRoot:applicationsDirectory
                                             error:&indexError]) {
                NSLog(@"[MosaicCompactStorage] replacement seed unavailable for %@: %@",
                      bundleName, indexError.localizedDescription ?: @"unknown error");
            }
        }

        NSError* moveError = nil;
        if (![NSFileManager.defaultManager moveItemAtURL:stagedBundle toURL:destination error:&moveError]) {
            if (backup != nil) {
                [compactStorage forgetBundleAtURL:backup applicationsRoot:applicationsDirectory];
                [NSFileManager.defaultManager moveItemAtURL:backup
                                                     toURL:destination
                                                     error:nil];
            }
            if (error != nullptr) {
                *error = moveError;
            }
            if (error != nullptr) *error = moveError;
            return nil;
        }

        NSError* compactError = nil;
        MOSAICCompactStorageResult* compactResult =
            [compactStorage compactBundleAtURL:destination
                              applicationsRoot:applicationsDirectory
                                         error:&compactError];
        if (compactError != nil) {
            // Compact storage is strictly an optimization. A healthy, ordinary
            // .app must remain installed even when cloning/indexing is unavailable.
            NSLog(@"[MosaicCompactStorage] %@ imported without full compaction: %@",
                  bundleName, compactError.localizedDescription);
        } else if (compactResult.clonedFiles > 0) {
            NSLog(@"[MosaicCompactStorage] %@: cloned %lu files (%lu exact, %lu delta), ~%llu payload bytes shared",
                  bundleName, (unsigned long)compactResult.clonedFiles,
                  (unsigned long)compactResult.exactClonedFiles,
                  (unsigned long)compactResult.deltaClonedFiles,
                  (unsigned long long)compactResult.estimatedSavedBytes);
        }
        if (backup != nil) {
            [compactStorage forgetBundleAtURL:backup applicationsRoot:applicationsDirectory];
            [NSFileManager.defaultManager removeItemAtURL:backup error:nil];
        }

        MOSAICLibraryEntry* entry = [self makeEntryFromBundle:destination
                                                         info:info
                                                   bundleName:bundleName
                                              executablePath:executableRelative];
        entry.guestKind = guestKind;
        entry.mobileDeviceFamilies = MOSAICDeviceFamiliesFromInfo(info, guestKind);
        NSIndexSet* replacedEntries = [_apps indexesOfObjectsPassingTest:^BOOL(
            MOSAICLibraryEntry* candidate, NSUInteger index, BOOL* stop) {
            (void)index;
            (void)stop;
            return [candidate.relativePath isEqualToString:bundleName];
        }];
        if (replacedEntries.count > 0) [_apps removeObjectsAtIndexes:replacedEntries];
        entry.orderIndex = (NSInteger)_apps.count;
        [_apps addObject:entry];
        return entry;
    } @finally {
        if (scoped) [url stopAccessingSecurityScopedResource];
        if (temporaryRoot != nil) [NSFileManager.defaultManager removeItemAtURL:temporaryRoot error:nil];
    }
}

- (MOSAICLibraryEntry*)importAndroidPackageAtURL:(NSURL*)url error:(NSError**)error {
#if !defined(MOSAIC_WITH_ANDROID_RUNTIME)
    if (error != nullptr) {
        *error = MOSAICLibraryError(10, MOSAICL(@"library.core.android_runtime_not_enabled"));
    }
    return nil;
#else
    BOOL scoped = [url startAccessingSecurityScopedResource];
    NSURL* stagingRoot = [NSURL fileURLWithPath:[NSTemporaryDirectory()
        stringByAppendingPathComponent:[@"MosaicAPK-" stringByAppendingString:NSUUID.UUID.UUIDString]]
        isDirectory:YES];
    @try {
        NSError* stageError = nil;
        if (![NSFileManager.defaultManager createDirectoryAtURL:stagingRoot
                                     withIntermediateDirectories:YES
                                                      attributes:nil
                                                           error:&stageError]) {
            if (error != nullptr) *error = stageError;
            return nil;
        }
        NSURL* stagedAPK = [stagingRoot URLByAppendingPathComponent:@"base.apk" isDirectory:NO];
        if (!MOSAICMaterializeProviderItem(url, stagedAPK, &stageError)) {
            if (error != nullptr) *error = stageError ?: MOSAICLibraryError(
                11, MOSAICL(@"library.core.invalid_android_package"));
            return nil;
        }

        mosaic::android::AndroidLaunchDescriptor descriptor;
        const auto status = mosaic::android::buildAndroidLaunchDescriptor(
            std::filesystem::path(stagedAPK.path.fileSystemRepresentation), descriptor);
        if (!status || !mosaic::process::ApplicationContainer::validAppKey(descriptor.packageName)) {
            if (error != nullptr) {
                NSString* detail = status.message.empty() ? nil : MOSAICStringFromStd(status.message);
                *error = MOSAICLibraryError(12,
                    detail.length > 0 ? detail : MOSAICL(@"library.core.invalid_android_package"));
            }
            return nil;
        }

        NSString* packageName = MOSAICStringFromStd(descriptor.packageName);
        NSURL* applicationsRoot = self.applicationsDirectory;
        NSURL* destination = [applicationsRoot URLByAppendingPathComponent:packageName isDirectory:YES];
        NSURL* installStage = [stagingRoot URLByAppendingPathComponent:@"install" isDirectory:YES];
        if (![NSFileManager.defaultManager createDirectoryAtURL:installStage
                                     withIntermediateDirectories:YES attributes:nil error:&stageError]) {
            if (error != nullptr) *error = stageError;
            return nil;
        }
        NSURL* installedAPK = [installStage URLByAppendingPathComponent:@"base.apk" isDirectory:NO];
        if (![NSFileManager.defaultManager moveItemAtURL:stagedAPK toURL:installedAPK error:&stageError]) {
            if (error != nullptr) *error = stageError;
            return nil;
        }

        MOSAICLibraryEntry* existing = nil;
        for (MOSAICLibraryEntry* candidate in _apps) {
            if (candidate.androidApplication && [candidate.bundleIdentifier isEqualToString:packageName]) {
                existing = candidate;
                break;
            }
        }

        NSURL* backup = nil;
        if ([NSFileManager.defaultManager fileExistsAtPath:destination.path]) {
            backup = [applicationsRoot URLByAppendingPathComponent:
                [NSString stringWithFormat:@".%@.%@.backup", packageName, NSUUID.UUID.UUIDString]
                                                      isDirectory:YES];
            if (![NSFileManager.defaultManager moveItemAtURL:destination toURL:backup error:&stageError]) {
                if (error != nullptr) *error = stageError;
                return nil;
            }
        }
        if (![NSFileManager.defaultManager moveItemAtURL:installStage toURL:destination error:&stageError]) {
            if (backup != nil) {
                [NSFileManager.defaultManager moveItemAtURL:backup toURL:destination error:nil];
            }
            if (error != nullptr) *error = stageError;
            return nil;
        }
        if (backup != nil) [NSFileManager.defaultManager removeItemAtURL:backup error:nil];

        MOSAICLibraryEntry* entry = existing ?: [[MOSAICLibraryEntry alloc] init];
        if (existing == nil) {
            entry.entryID = NSUUID.UUID.UUIDString;
            entry.importedAt = [NSDate date];
            entry.orderIndex = (NSInteger)_apps.count;
            entry.launchCount = 0;
            entry.totalExecutionTime = 0;
        }
        entry.name = packageName;
        entry.bundleIdentifier = packageName;
        entry.version = descriptor.versionName.empty()
            ? [NSString stringWithFormat:@"%llu", (unsigned long long)descriptor.versionCode]
            : MOSAICStringFromStd(descriptor.versionName);
        entry.executablePath = @"base.apk";
        entry.relativePath = packageName;
        entry.bundleURL = destination;
        entry.guestKind = MOSAICGuestKindAndroid;
        entry.mobileDeviceFamilies = MOSAICMobileDeviceFamilyNone;
        if (existing == nil) [_apps addObject:entry];
        return entry;
    } @finally {
        if (scoped) [url stopAccessingSecurityScopedResource];
        [NSFileManager.defaultManager removeItemAtURL:stagingRoot error:nil];
    }
#endif
}

- (MOSAICLibraryEntry*)importArchiveAtURL:(NSURL*)url error:(NSError**)error {
    BOOL scoped = [url startAccessingSecurityScopedResource];
    NSURL* temporaryDirectory = nil;
    @try {
        NSString* unique = NSUUID.UUID.UUIDString;
        temporaryDirectory = [NSURL fileURLWithPath:[NSTemporaryDirectory()
            stringByAppendingPathComponent:[@"MosaicImport-" stringByAppendingString:unique]]];
        NSArray<NSString*>* extracted = [MosaicZip extractArchiveAtURL:url
                                                           toDirectory:temporaryDirectory
                                                                 error:error];
        if (!extracted) return nil;
        NSArray<NSURL*>* bundles = [MosaicZip appBundlesInDirectory:temporaryDirectory];
        if (bundles.count == 0) {
            if (error != nullptr) {
                *error = [NSError errorWithDomain:@"dev.mosaic.library" code:4 userInfo:@{
                    NSLocalizedDescriptionKey :
                        MOSAICL(@"library.core.the_archive_contains_no_macos_app_bundle")
                }];
            }
            return nil;
        }
        return [self importAppBundleAtURL:bundles.firstObject error:error];
    } @finally {
        if (scoped) [url stopAccessingSecurityScopedResource];
        if (temporaryDirectory != nil) {
            [NSFileManager.defaultManager removeItemAtURL:temporaryDirectory error:nil];
        }
    }
}

- (MOSAICLibraryEntry*)importDiskImageAtURL:(NSURL*)url error:(NSError**)error {
    return [self importDiskImageAtURL:url progress:nil error:error];
}

- (MOSAICLibraryEntry*)importDiskImageAtURL:(NSURL*)url
                                    progress:(MOSAICDiskImageProgressHandler _Nullable)progress
                                       error:(NSError**)error {
    BOOL scoped = [url startAccessingSecurityScopedResource];
    NSURL* temporaryDirectory = [NSURL fileURLWithPath:
        [NSTemporaryDirectory() stringByAppendingPathComponent:
            [@"MosaicDMG-" stringByAppendingString:NSUUID.UUID.UUIDString]]
        isDirectory:YES];
    @try {
        NSArray<NSURL*>* bundles = [MOSAICDiskImage extractApplicationBundlesAtURL:url
                                                                       toDirectory:temporaryDirectory
                                                                          progress:progress
                                                                             error:error];
        if (bundles.count == 0) {
            if (error != nullptr && *error == nil) {
                *error = [NSError errorWithDomain:@"dev.mosaic.library" code:5 userInfo:@{
                    NSLocalizedDescriptionKey : MOSAICL(@"library.core.the_dmg_contains_no_macos_app_bundle")
                }];
            }
            return nil;
        }
        return [self importAppBundleAtURL:bundles.firstObject error:error];
    } @finally {
        if (scoped) [url stopAccessingSecurityScopedResource];
        [NSFileManager.defaultManager removeItemAtURL:temporaryDirectory error:nil];
    }
}

- (MOSAICLibraryEntry*)importPackageAtURL:(NSURL*)url
                                  progress:(MOSAICPackageProgressHandler _Nullable)progress
                                     error:(NSError**)error {
    BOOL scoped = [url startAccessingSecurityScopedResource];
    NSURL* temporaryDirectory = [NSURL fileURLWithPath:
        [NSTemporaryDirectory() stringByAppendingPathComponent:
            [@"MosaicPKG-" stringByAppendingString:NSUUID.UUID.UUIDString]]
        isDirectory:YES];
    @try {
        NSArray<NSURL*>* bundles = [MOSAICPackage extractApplicationBundlesAtURL:url
                                                                     toDirectory:temporaryDirectory
                                                                        progress:progress
                                                                           error:error];
        if (bundles.count == 0) {
            if (error != nullptr && *error == nil) {
                *error = [NSError errorWithDomain:@"dev.mosaic.library" code:8 userInfo:@{
                    NSLocalizedDescriptionKey : MOSAICL(@"library.core.the_pkg_contains_no_macos_app_bundle")
                }];
            }
            return nil;
        }
        return [self importAppBundleAtURL:bundles.firstObject error:error];
    } @finally {
        if (scoped) [url stopAccessingSecurityScopedResource];
        [NSFileManager.defaultManager removeItemAtURL:temporaryDirectory error:nil];
    }
}

- (MOSAICLibraryEntry*)importXIPAtURL:(NSURL*)url
                              progress:(MOSAICXIPProgressHandler _Nullable)progress
                                 error:(NSError**)error {
    BOOL scoped = [url startAccessingSecurityScopedResource];
    NSURL* temporaryDirectory = [NSURL fileURLWithPath:
        [NSTemporaryDirectory() stringByAppendingPathComponent:
            [@"MosaicXIP-" stringByAppendingString:NSUUID.UUID.UUIDString]]
        isDirectory:YES];
    @try {
        NSArray<NSURL*>* bundles = [MOSAICXIP extractApplicationBundlesAtURL:url
                                                                 toDirectory:temporaryDirectory
                                                                    progress:progress
                                                                       error:error];
        if (bundles.count == 0) {
            if (error != nullptr && *error == nil) {
                *error = [NSError errorWithDomain:@"dev.mosaic.library" code:9 userInfo:@{
                    NSLocalizedDescriptionKey : MOSAICL(@"library.core.the_xip_contains_no_macos_app_bundle")
                }];
            }
            return nil;
        }
        return [self importAppBundleAtURL:bundles.firstObject error:error];
    } @finally {
        if (scoped) [url stopAccessingSecurityScopedResource];
        [NSFileManager.defaultManager removeItemAtURL:temporaryDirectory error:nil];
    }
}

- (MOSAICLibraryEntry*)makeEntryFromBundle:(NSURL*)bundleURL
                                      info:(NSDictionary*)info
                                bundleName:(NSString*)bundleName
                           executablePath:(NSString*)executablePath {
    MOSAICLibraryEntry* entry = [[MOSAICLibraryEntry alloc] init];
    entry.entryID = NSUUID.UUID.UUIDString;
    NSString* displayName = info[@"CFBundleDisplayName"];
    if (displayName.length == 0) displayName = info[@"CFBundleName"];
    if (displayName.length == 0) displayName = [bundleName stringByDeletingPathExtension];
    entry.name = displayName;
    entry.bundleIdentifier = info[@"CFBundleIdentifier"];
    entry.version = info[@"CFBundleShortVersionString"];
    entry.executablePath = executablePath;
    entry.relativePath = bundleName;
    entry.bundleURL = bundleURL;
    entry.importedAt = [NSDate date];
    entry.guestKind = MOSAICGuestKindMacOS;
    entry.mobileDeviceFamilies = MOSAICMobileDeviceFamilyNone;
    entry.orderIndex = (NSInteger)_apps.count;
    return entry;
}

#pragma mark - Mutations

- (void)removeEntry:(MOSAICLibraryEntry*)entry {
    NSURL* bundleURL = [self bundleURLForEntry:entry];
    [MOSAICCompactStorage.sharedStorage forgetBundleAtURL:bundleURL
                                          applicationsRoot:self.applicationsDirectory];
    [NSFileManager.defaultManager removeItemAtURL:bundleURL error:nil];
    [_apps removeObject:entry];
    [_iconCache removeObjectForKey:entry.entryID];
    [self save];
}

- (void)markLaunched:(MOSAICLibraryEntry*)entry duration:(NSTimeInterval)duration {
    entry.lastLaunchAt = [NSDate date];
    entry.launchCount += 1;
    entry.totalExecutionTime += duration;
    [self save];
}

- (void)reorderApps:(NSArray<MOSAICLibraryEntry*>*)orderedApps {
    [orderedApps enumerateObjectsUsingBlock:^(MOSAICLibraryEntry* entry,
                                              NSUInteger index,
                                              BOOL* stop) {
        (void)stop;
        entry.orderIndex = (NSInteger)index;
    }];
    [self save];
}

#pragma mark - Sizes

- (uint64_t)bundleSizeForEntry:(MOSAICLibraryEntry*)entry {
    NSURL* bundleURL = [self bundleURLForEntry:entry];
    NSDirectoryEnumerator* enumerator = [NSFileManager.defaultManager
        enumeratorAtURL:bundleURL
 includingPropertiesForKeys:@[ NSURLFileSizeKey, NSURLIsDirectoryKey ]
                    options:0
               errorHandler:nil];
    uint64_t total = 0;
    for (NSURL* fileURL in enumerator) {
        NSNumber* isDirectory = nil;
        NSNumber* fileSize = nil;
        [fileURL getResourceValue:&isDirectory forKey:NSURLIsDirectoryKey error:nil];
        if (isDirectory.boolValue) continue;
        [fileURL getResourceValue:&fileSize forKey:NSURLFileSizeKey error:nil];
        total += fileSize.unsignedLongLongValue;
    }
    return total;
}

- (uint64_t)totalLibrarySize {
    uint64_t total = 0;
    for (MOSAICLibraryEntry* entry in _apps) total += [self bundleSizeForEntry:entry];
    return total;
}

#pragma mark - Icons

- (nullable UIImage*)nativeMobileIconForEntry:(MOSAICLibraryEntry*)entry {
    if (!entry.nativeMobileApplication || entry.bundleURL == nil) return nil;
    NSDictionary* info = [NSDictionary dictionaryWithContentsOfURL:
        [entry.bundleURL URLByAppendingPathComponent:@"Info.plist"]] ?: @{};
    NSMutableOrderedSet<NSString*>* candidateNames = [NSMutableOrderedSet orderedSet];
    NSDictionary* icons = [info[@"CFBundleIcons"] isKindOfClass:NSDictionary.class] ? info[@"CFBundleIcons"] : nil;
    NSDictionary* primary = [icons[@"CFBundlePrimaryIcon"] isKindOfClass:NSDictionary.class]
        ? icons[@"CFBundlePrimaryIcon"] : nil;
    NSArray* declared = [primary[@"CFBundleIconFiles"] isKindOfClass:NSArray.class]
        ? primary[@"CFBundleIconFiles"] : nil;
    for (NSString* name in declared) {
        if ([name isKindOfClass:NSString.class] && name.length > 0) [candidateNames addObject:name];
    }
    NSArray* legacy = [info[@"CFBundleIconFiles"] isKindOfClass:NSArray.class] ? info[@"CFBundleIconFiles"] : nil;
    for (NSString* name in legacy) {
        if ([name isKindOfClass:NSString.class] && name.length > 0) [candidateNames addObject:name];
    }

    NSArray<NSURL*>* rootFiles = [NSFileManager.defaultManager
        contentsOfDirectoryAtURL:entry.bundleURL
        includingPropertiesForKeys:nil options:0 error:nil];
    for (NSURL* file in rootFiles) {
        NSString* lower = file.lastPathComponent.lowercaseString;
        if ([file.pathExtension.lowercaseString isEqualToString:@"png"] &&
            [lower containsString:@"icon"]) {
            [candidateNames addObject:file.lastPathComponent];
        }
    }

    UIImage* best = nil;
    CGFloat bestPixels = 0;
    for (NSString* candidate in candidateNames) {
        NSMutableArray<NSString*>* names = [NSMutableArray arrayWithObject:candidate];
        if (candidate.pathExtension.length == 0) [names addObject:[candidate stringByAppendingPathExtension:@"png"]];
        for (NSString* name in names) {
            UIImage* image = [UIImage imageWithContentsOfFile:
                [entry.bundleURL URLByAppendingPathComponent:name].path];
            if (image == nil) continue;
            CGFloat pixels = image.size.width * image.size.height * image.scale * image.scale;
            if (pixels > bestPixels) {
                best = image;
                bestPixels = pixels;
            }
        }
    }
    return best;
}

- (UIImage*)iconForEntry:(MOSAICLibraryEntry*)entry {
    UIImage* cached = [self.iconCache objectForKey:entry.entryID];
    if (cached) return cached;
    UIImage* icon = [self nativeMobileIconForEntry:entry];
    if (!icon) {
        NSURL* icnsURL = entry.ICNSURL;
        if (icnsURL != nil) {
            NSData* data = [NSData dataWithContentsOfURL:icnsURL];
            icon = [MOSAICLibraryEntry imageFromICNSData:data];
        }
    }
    if (!icon) icon = [self monogramForEntry:entry];
    if (icon) [self.iconCache setObject:icon forKey:entry.entryID];
    return icon;
}

- (UIImage*)monogramForEntry:(MOSAICLibraryEntry*)entry {
    NSString* initial = entry.name.length > 0 ? [[entry.name substringToIndex:1] uppercaseString] : @"?";
    CGFloat size = 120.0;
    UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
    format.opaque = NO;
    format.scale = 3.0;
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc]
        initWithSize:CGSizeMake(size, size) format:format];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        UIColor* background = [UIColor colorWithDynamicProvider:^UIColor*(UITraitCollection* traits) {
            return traits.userInterfaceStyle == UIUserInterfaceStyleDark
                ? [UIColor colorWithWhite:0.22 alpha:1.0]
                : [UIColor colorWithWhite:0.92 alpha:1.0];
        }];
        [background setFill];
        UIBezierPath* path = [UIBezierPath bezierPathWithRoundedRect:CGRectMake(0, 0, size, size)
                                                        cornerRadius:size * 0.225];
        [path fill];
        UIColor* textColor = [UIColor colorWithDynamicProvider:^UIColor*(UITraitCollection* traits) {
            return traits.userInterfaceStyle == UIUserInterfaceStyleDark ? UIColor.whiteColor : UIColor.blackColor;
        }];
        NSDictionary* attributes = @{
            NSFontAttributeName : [UIFont systemFontOfSize:size * 0.45 weight:UIFontWeightSemibold],
            NSForegroundColorAttributeName : textColor,
        };
        CGSize textSize = [initial sizeWithAttributes:attributes];
        [initial drawAtPoint:CGPointMake((size - textSize.width) / 2.0,
                                         (size - textSize.height) / 2.0)
              withAttributes:attributes];
    }];
}

#pragma mark - Formatting

+ (NSString*)formattedSize:(uint64_t)bytes {
    static NSByteCountFormatter* formatter;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        formatter = [[NSByteCountFormatter alloc] init];
        formatter.countStyle = NSByteCountFormatterCountStyleFile;
        formatter.allowedUnits = NSByteCountFormatterUseAll;
    });
    return [formatter stringFromByteCount:(long long)bytes];
}

+ (NSString*)formattedDate:(NSDate*)date {
    if (!date) return @"—";
    static NSDateFormatter* formatter;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        formatter = [[NSDateFormatter alloc] init];
        formatter.dateStyle = NSDateFormatterMediumStyle;
        formatter.timeStyle = NSDateFormatterShortStyle;
    });
    return [formatter stringFromDate:date];
}

@end

NS_ASSUME_NONNULL_END
