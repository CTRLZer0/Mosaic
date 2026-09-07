/*
 * Mosaic — transparent APFS compact storage for application bundles.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicCompactStorage.h"

#import <CommonCrypto/CommonDigest.h>
#import <copyfile.h>
#import <sys/clonefile.h>
#import <sys/stat.h>
#import <fcntl.h>
#import <unistd.h>

#include <array>
#include <cerrno>

NSErrorDomain const MOSAICCompactStorageErrorDomain = @"dev.mosaic.compact-storage";

namespace {
constexpr uint64_t kMinimumCloneBytes = 4096;
constexpr NSUInteger kMaximumAnchorsPerDigest = 4;
NSString* const kIndexDirectoryName = @".mosaic-compact";
NSString* const kIndexFileName = @"index-v1.plist";
constexpr NSInteger kIndexVersion = 1;

enum MOSAICCompactStorageErrorCode : NSInteger {
    MOSAICCompactStorageErrorInvalidRoot = 1,
    MOSAICCompactStorageErrorBundleOutsideRoot = 2,
    MOSAICCompactStorageErrorIndexWrite = 3,
};

NSError* StorageError(MOSAICCompactStorageErrorCode code, NSString* description) {
    return [NSError errorWithDomain:MOSAICCompactStorageErrorDomain
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey: description}];
}

NSString* ResolvedPath(NSURL* url) {
    if (url == nil) return nil;
    return url.URLByResolvingSymlinksInPath.URLByStandardizingPath.path;
}

BOOL PathIsContained(NSString* path, NSString* root) {
    if (path.length == 0 || root.length == 0) return NO;
    if ([path isEqualToString:root]) return YES;
    return [path hasPrefix:[root stringByAppendingString:@"/"]];
}

BOOL SafeRelativePath(NSString* path) {
    if (![path isKindOfClass:NSString.class] || path.length == 0 || path.length > 16384 ||
        [path hasPrefix:@"/"]) return NO;
    for (NSString* component in path.pathComponents) {
        if ([component isEqualToString:@".."] || [component isEqualToString:@"."] ||
            component.length == 0) return NO;
    }
    return YES;
}

NSString* RelativePathForURL(NSURL* url, NSURL* root) {
    NSString* rootPath = ResolvedPath(root);
    NSString* path = ResolvedPath(url);
    if (!PathIsContained(path, rootPath) || [path isEqualToString:rootPath]) return nil;
    NSString* relative = [path substringFromIndex:rootPath.length + 1];
    return SafeRelativePath(relative) ? relative : nil;
}

NSURL* URLForRelativePath(NSString* relative, NSURL* root) {
    if (!SafeRelativePath(relative)) return nil;
    NSURL* candidate = [root URLByAppendingPathComponent:relative];
    return PathIsContained(ResolvedPath(candidate), ResolvedPath(root)) ? candidate : nil;
}

NSString* HexDigest(const unsigned char* bytes, size_t length) {
    NSMutableString* value = [NSMutableString stringWithCapacity:length * 2];
    for (size_t i = 0; i < length; ++i) [value appendFormat:@"%02x", bytes[i]];
    return value;
}

NSString* SHA256ForRegularFile(NSURL* url, uint64_t* sizeOut) {
    if (sizeOut != nullptr) *sizeOut = 0;
    int fd = open(url.fileSystemRepresentation, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return nil;

    struct stat before{};
    if (fstat(fd, &before) != 0 || !S_ISREG(before.st_mode) || before.st_size < 0) {
        close(fd);
        return nil;
    }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CC_SHA256_CTX context{};
    CC_SHA256_Init(&context);
    std::array<unsigned char, 256 * 1024> buffer{};
    for (;;) {
        ssize_t count = read(fd, buffer.data(), buffer.size());
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) {
            close(fd);
            return nil;
        }
        if (count == 0) break;
        CC_SHA256_Update(&context, buffer.data(), static_cast<CC_LONG>(count));
    }
    unsigned char digest[CC_SHA256_DIGEST_LENGTH]{};
    CC_SHA256_Final(digest, &context);
#pragma clang diagnostic pop

    struct stat after{};
    const BOOL stable = fstat(fd, &after) == 0 && before.st_dev == after.st_dev &&
        before.st_ino == after.st_ino && before.st_size == after.st_size &&
        before.st_mtimespec.tv_sec == after.st_mtimespec.tv_sec &&
        before.st_mtimespec.tv_nsec == after.st_mtimespec.tv_nsec;
    close(fd);
    if (!stable) return nil;
    if (sizeOut != nullptr) *sizeOut = static_cast<uint64_t>(before.st_size);
    return HexDigest(digest, sizeof(digest));
}

BOOL RegularFileHasSize(NSURL* url, uint64_t expectedSize) {
    struct stat st{};
    return lstat(url.fileSystemRepresentation, &st) == 0 && S_ISREG(st.st_mode) &&
        st.st_size >= 0 && static_cast<uint64_t>(st.st_size) == expectedSize;
}

NSURL* IndexDirectoryURL(NSURL* root) {
    return [root URLByAppendingPathComponent:kIndexDirectoryName isDirectory:YES];
}

NSURL* IndexURL(NSURL* root) {
    return [IndexDirectoryURL(root) URLByAppendingPathComponent:kIndexFileName];
}

NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* LoadAnchors(NSURL* root,
                                                                        BOOL* bootstrapped) {
    if (bootstrapped != nullptr) *bootstrapped = NO;
    NSDictionary* plist = [NSDictionary dictionaryWithContentsOfURL:IndexURL(root)];
    if (![plist isKindOfClass:NSDictionary.class] ||
        ![plist[@"version"] isKindOfClass:NSNumber.class] ||
        [plist[@"version"] integerValue] != kIndexVersion ||
        ![plist[@"anchors"] isKindOfClass:NSDictionary.class]) {
        return [NSMutableDictionary dictionary];
    }
    if (bootstrapped != nullptr) *bootstrapped = [plist[@"bootstrapped"] boolValue];

    NSMutableDictionary* result = [NSMutableDictionary dictionary];
    [(NSDictionary*)plist[@"anchors"] enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL* stop) {
        (void)stop;
        if (![key isKindOfClass:NSString.class] || [(NSString*)key length] != 64 ||
            ![value isKindOfClass:NSArray.class]) return;
        NSMutableArray* paths = [NSMutableArray arrayWithCapacity:kMaximumAnchorsPerDigest];
        for (id rawPath in (NSArray*)value) {
            if (paths.count >= kMaximumAnchorsPerDigest) break;
            if ([rawPath isKindOfClass:NSString.class] && SafeRelativePath(rawPath) &&
                ![paths containsObject:rawPath]) [paths addObject:rawPath];
        }
        if (paths.count > 0) result[key] = paths;
    }];
    return result;
}

BOOL SaveAnchors(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                 NSURL* root, NSError** error) {
    NSError* directoryError = nil;
    if (![NSFileManager.defaultManager createDirectoryAtURL:IndexDirectoryURL(root)
                                withIntermediateDirectories:YES
                                                 attributes:nil
                                                      error:&directoryError]) {
        if (error != nullptr) *error = directoryError;
        return NO;
    }
    NSDictionary* plist = @{
        @"version": @(kIndexVersion),
        @"bootstrapped": @YES,
        @"anchors": anchors,
    };
    NSError* serializationError = nil;
    NSData* data = [NSPropertyListSerialization dataWithPropertyList:plist
                                                               format:NSPropertyListBinaryFormat_v1_0
                                                              options:0
                                                                error:&serializationError];
    if (data == nil) {
        if (error != nullptr) *error = serializationError;
        return NO;
    }
    NSError* writeError = nil;
    if (![data writeToURL:IndexURL(root) options:NSDataWritingAtomic error:&writeError]) {
        if (error != nullptr) *error = writeError;
        return NO;
    }
    return YES;
}

void AddAnchor(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
               NSString* digest, NSString* relative) {
    if (digest.length != 64 || !SafeRelativePath(relative)) return;
    NSMutableArray<NSString*>* paths = anchors[digest];
    if (paths == nil) {
        paths = [NSMutableArray array];
        anchors[digest] = paths;
    }
    [paths removeObject:relative];
    [paths insertObject:relative atIndex:0];
    while (paths.count > kMaximumAnchorsPerDigest) [paths removeLastObject];
}

NSURL* VerifiedCandidate(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                         NSString* digest, uint64_t size, NSString* currentRelative,
                         NSURL* root, NSMutableDictionary<NSString*, NSString*>* verified) {
    NSMutableArray<NSString*>* paths = anchors[digest];
    if (paths.count == 0) return nil;
    NSMutableIndexSet* stale = [NSMutableIndexSet indexSet];
    for (NSUInteger index = 0; index < paths.count; ++index) {
        NSString* relative = paths[index];
        if ([relative isEqualToString:currentRelative]) continue;
        NSURL* candidate = URLForRelativePath(relative, root);
        if (candidate == nil || !RegularFileHasSize(candidate, size)) {
            [stale addIndex:index];
            continue;
        }
        if (![verified[relative] isEqualToString:digest]) {
            uint64_t candidateSize = 0;
            NSString* candidateDigest = SHA256ForRegularFile(candidate, &candidateSize);
            if (candidateSize != size || ![candidateDigest isEqualToString:digest]) {
                [stale addIndex:index];
                continue;
            }
            verified[relative] = digest;
        }
        if (stale.count > 0) [paths removeObjectsAtIndexes:stale];
        return candidate;
    }
    if (stale.count > 0) [paths removeObjectsAtIndexes:stale];
    if (paths.count == 0) [anchors removeObjectForKey:digest];
    return nil;
}

BOOL ReplaceFileWithClone(NSURL* candidate, NSURL* original) {
    NSURL* parent = original.URLByDeletingLastPathComponent;
    NSString* temporaryName = [NSString stringWithFormat:@".%@.mosaic-clone-%@",
        original.lastPathComponent, NSUUID.UUID.UUIDString];
    NSURL* temporary = [parent URLByAppendingPathComponent:temporaryName];
    const char* candidatePath = candidate.fileSystemRepresentation;
    const char* originalPath = original.fileSystemRepresentation;
    const char* temporaryPath = temporary.fileSystemRepresentation;

    if (clonefile(candidatePath, temporaryPath, CLONE_NOFOLLOW | CLONE_NOOWNERCOPY) != 0) {
        return NO;
    }
    const copyfile_flags_t metadataFlags = COPYFILE_METADATA | COPYFILE_NOFOLLOW;
    if (copyfile(originalPath, temporaryPath, nullptr, metadataFlags) != 0) {
        unlink(temporaryPath);
        return NO;
    }
    if (rename(temporaryPath, originalPath) != 0) {
        unlink(temporaryPath);
        return NO;
    }
    return YES;
}

NSArray<NSURL*>* RegularFilesInBundle(NSURL* bundleURL) {
    NSArray* keys = @[NSURLIsRegularFileKey, NSURLIsDirectoryKey, NSURLIsSymbolicLinkKey,
                      NSURLFileSizeKey];
    NSDirectoryEnumerator<NSURL*>* enumerator = [NSFileManager.defaultManager
        enumeratorAtURL:bundleURL includingPropertiesForKeys:keys options:0
        errorHandler:^BOOL(NSURL* url, NSError* error) {
            (void)url;
            (void)error;
            return YES;
        }];
    NSMutableArray<NSURL*>* files = [NSMutableArray array];
    for (NSURL* url in enumerator) {
        NSDictionary* values = [url resourceValuesForKeys:keys error:nil];
        if ([values[NSURLIsSymbolicLinkKey] boolValue]) {
            if ([values[NSURLIsDirectoryKey] boolValue]) [enumerator skipDescendants];
            continue;
        }
        if ([values[NSURLIsRegularFileKey] boolValue]) [files addObject:url];
    }
    return files;
}

void RegisterBundle(NSURL* bundleURL, NSURL* root,
                    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors) {
    for (NSURL* file in RegularFilesInBundle(bundleURL)) {
        @autoreleasepool {
            uint64_t size = 0;
            NSString* digest = SHA256ForRegularFile(file, &size);
            if (digest == nil || size < kMinimumCloneBytes) continue;
            NSString* relative = RelativePathForURL(file, root);
            if (relative != nil) AddAnchor(anchors, digest, relative);
        }
    }
}

void BootstrapExistingApplications(NSURL* root,
                                   NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors) {
    NSArray* keys = @[NSURLIsDirectoryKey, NSURLIsSymbolicLinkKey];
    NSArray<NSURL*>* children = [NSFileManager.defaultManager contentsOfDirectoryAtURL:root
        includingPropertiesForKeys:keys options:NSDirectoryEnumerationSkipsHiddenFiles error:nil];
    for (NSURL* child in children) {
        NSDictionary* values = [child resourceValuesForKeys:keys error:nil];
        if (![values[NSURLIsDirectoryKey] boolValue] || [values[NSURLIsSymbolicLinkKey] boolValue] ||
            ![child.pathExtension.lowercaseString isEqualToString:@"app"]) continue;
        RegisterBundle(child, root, anchors);
    }
}
}  // namespace

@interface MOSAICCompactStorageResult ()
@property(nonatomic, readwrite) NSUInteger filesScanned;
@property(nonatomic, readwrite) NSUInteger eligibleFiles;
@property(nonatomic, readwrite) NSUInteger clonedFiles;
@property(nonatomic, readwrite) NSUInteger hashFailures;
@property(nonatomic, readwrite) NSUInteger cloneFailures;
@property(nonatomic, readwrite) uint64_t logicalBytesScanned;
@property(nonatomic, readwrite) uint64_t eligibleBytes;
@property(nonatomic, readwrite) uint64_t estimatedSavedBytes;
@end

@implementation MOSAICCompactStorageResult
@end

@implementation MOSAICCompactStorage {
    dispatch_queue_t _queue;
}

+ (instancetype)sharedStorage {
    static MOSAICCompactStorage* storage;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ storage = [[MOSAICCompactStorage alloc] initPrivate]; });
    return storage;
}

- (instancetype)initPrivate {
    self = [super init];
    if (self) _queue = dispatch_queue_create("dev.mosaic.compact-storage", DISPATCH_QUEUE_SERIAL);
    return self;
}

- (instancetype)init {
    return MOSAICCompactStorage.sharedStorage;
}

- (MOSAICCompactStorageResult*)compactBundleAtURL:(NSURL*)bundleURL
                                applicationsRoot:(NSURL*)applicationsRoot
                                           error:(NSError**)error {
    MOSAICCompactStorageResult* result = [[MOSAICCompactStorageResult alloc] init];
    if (bundleURL == nil || applicationsRoot == nil || ResolvedPath(applicationsRoot).length == 0) {
        if (error != nullptr) *error = StorageError(MOSAICCompactStorageErrorInvalidRoot,
            @"Compact storage requires a valid Applications root.");
        return result;
    }
    if (!PathIsContained(ResolvedPath(bundleURL), ResolvedPath(applicationsRoot))) {
        if (error != nullptr) *error = StorageError(MOSAICCompactStorageErrorBundleOutsideRoot,
            @"Compact storage refuses to optimize a bundle outside /Applications.");
        return result;
    }

    __block NSError* operationError = nil;
    dispatch_sync(_queue, ^{
        BOOL bootstrapped = NO;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped);
        if (!bootstrapped) BootstrapExistingApplications(applicationsRoot, anchors);
        NSMutableDictionary<NSString*, NSString*>* verified = [NSMutableDictionary dictionary];

        for (NSURL* file in RegularFilesInBundle(bundleURL)) {
            @autoreleasepool {
                result.filesScanned += 1;
                struct stat st{};
                if (lstat(file.fileSystemRepresentation, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0) {
                    result.hashFailures += 1;
                    continue;
                }
                const uint64_t nominalSize = static_cast<uint64_t>(st.st_size);
                result.logicalBytesScanned += nominalSize;
                if (nominalSize < kMinimumCloneBytes) continue;

                uint64_t size = 0;
                NSString* digest = SHA256ForRegularFile(file, &size);
                if (digest == nil || size != nominalSize) {
                    result.hashFailures += 1;
                    continue;
                }
                result.eligibleFiles += 1;
                result.eligibleBytes += size;
                NSString* relative = RelativePathForURL(file, applicationsRoot);
                if (relative == nil) {
                    result.hashFailures += 1;
                    continue;
                }

                NSURL* candidate = VerifiedCandidate(anchors, digest, size, relative,
                                                     applicationsRoot, verified);
                if (candidate != nil) {
                    if (ReplaceFileWithClone(candidate, file)) {
                        result.clonedFiles += 1;
                        result.estimatedSavedBytes += size;
                        verified[relative] = digest;
                    } else {
                        result.cloneFailures += 1;
                    }
                }
                AddAnchor(anchors, digest, relative);
            }
        }

        NSError* indexError = nil;
        if (!SaveAnchors(anchors, applicationsRoot, &indexError)) {
            operationError = StorageError(MOSAICCompactStorageErrorIndexWrite,
                [NSString stringWithFormat:@"The compact-storage index could not be saved: %@",
                                           indexError.localizedDescription ?: @"unknown error"]);
        }
    });
    if (error != nullptr) *error = operationError;
    return result;
}

- (BOOL)indexBundleAtURL:(NSURL*)bundleURL
        applicationsRoot:(NSURL*)applicationsRoot
                   error:(NSError**)error {
    if (bundleURL == nil || applicationsRoot == nil || ResolvedPath(applicationsRoot).length == 0) {
        if (error != nullptr) *error = StorageError(MOSAICCompactStorageErrorInvalidRoot,
            @"Compact storage requires a valid Applications root.");
        return NO;
    }
    if (!PathIsContained(ResolvedPath(bundleURL), ResolvedPath(applicationsRoot))) {
        if (error != nullptr) *error = StorageError(MOSAICCompactStorageErrorBundleOutsideRoot,
            @"Compact storage refuses to index a bundle outside /Applications.");
        return NO;
    }

    __block BOOL saved = NO;
    __block NSError* operationError = nil;
    dispatch_sync(_queue, ^{
        BOOL bootstrapped = NO;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped);
        if (!bootstrapped) BootstrapExistingApplications(applicationsRoot, anchors);
        RegisterBundle(bundleURL, applicationsRoot, anchors);
        NSError* indexError = nil;
        saved = SaveAnchors(anchors, applicationsRoot, &indexError);
        if (!saved) operationError = StorageError(MOSAICCompactStorageErrorIndexWrite,
            [NSString stringWithFormat:@"The compact-storage index could not be saved: %@",
                                       indexError.localizedDescription ?: @"unknown error"]);
    });
    if (error != nullptr) *error = operationError;
    return saved;
}

- (void)forgetBundleAtURL:(NSURL*)bundleURL applicationsRoot:(NSURL*)applicationsRoot {
    if (bundleURL == nil || applicationsRoot == nil) return;
    NSString* bundleRelative = RelativePathForURL(bundleURL, applicationsRoot);
    if (bundleRelative.length == 0) return;
    NSString* prefix = [bundleRelative stringByAppendingString:@"/"];

    dispatch_sync(_queue, ^{
        BOOL bootstrapped = NO;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped);
        NSArray<NSString*>* digests = anchors.allKeys.copy;
        for (NSString* digest in digests) {
            NSMutableArray<NSString*>* paths = anchors[digest];
            NSIndexSet* owned = [paths indexesOfObjectsPassingTest:^BOOL(NSString* path,
                                                                         NSUInteger index,
                                                                         BOOL* stop) {
                (void)index;
                (void)stop;
                return [path isEqualToString:bundleRelative] || [path hasPrefix:prefix];
            }];
            if (owned.count > 0) [paths removeObjectsAtIndexes:owned];
            if (paths.count == 0) [anchors removeObjectForKey:digest];
        }
        NSError* ignored = nil;
        SaveAnchors(anchors, applicationsRoot, &ignored);
    });
}

@end
