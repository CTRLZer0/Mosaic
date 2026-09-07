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

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>

NSErrorDomain const MOSAICCompactStorageErrorDomain = @"dev.mosaic.compact-storage";

namespace {
constexpr uint64_t kMinimumCloneBytes = 4096;
constexpr uint64_t kMinimumDeltaCloneBytes = 256 * 1024;
constexpr NSUInteger kMaximumAnchorsPerDigest = 4;
constexpr NSUInteger kDeltaSampleCount = 8;
constexpr size_t kDeltaSampleBytes = 4096;
constexpr size_t kDeltaWindowBytes = 256 * 1024;
constexpr size_t kDeltaGranuleBytes = 16 * 1024;
constexpr double kMinimumDeltaSimilarity = 0.50;
NSString* const kIndexDirectoryName = @".mosaic-compact";
NSString* const kIndexFileName = @"index.plist";
NSString* const kLegacyIndexFileName = @"index-v1.plist";
constexpr NSInteger kIndexVersion = 2;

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

NSURL* LegacyIndexURL(NSURL* root) {
    return [IndexDirectoryURL(root) URLByAppendingPathComponent:kLegacyIndexFileName];
}

NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* LoadAnchors(
    NSURL* root, BOOL* bootstrapped,
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>** familiesOut) {
    if (bootstrapped != nullptr) *bootstrapped = NO;
    if (familiesOut != nullptr) *familiesOut = [NSMutableDictionary dictionary];
    NSDictionary* plist = [NSDictionary dictionaryWithContentsOfURL:IndexURL(root)];
    BOOL legacy = NO;
    if (![plist isKindOfClass:NSDictionary.class]) {
        plist = [NSDictionary dictionaryWithContentsOfURL:LegacyIndexURL(root)];
        legacy = [plist isKindOfClass:NSDictionary.class];
    }
    if (![plist isKindOfClass:NSDictionary.class] ||
        ![plist[@"version"] isKindOfClass:NSNumber.class] ||
        ![plist[@"anchors"] isKindOfClass:NSDictionary.class]) {
        return [NSMutableDictionary dictionary];
    }
    const NSInteger version = [plist[@"version"] integerValue];
    if ((!legacy && version != kIndexVersion) || (legacy && version != 1))
        return [NSMutableDictionary dictionary];
    if (bootstrapped != nullptr) *bootstrapped = !legacy && [plist[@"bootstrapped"] boolValue];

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

    if (familiesOut != nullptr && [plist[@"families"] isKindOfClass:NSDictionary.class]) {
        NSMutableDictionary* families = [NSMutableDictionary dictionary];
        [(NSDictionary*)plist[@"families"] enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL* stop) {
            (void)stop;
            if (![key isKindOfClass:NSString.class] || !SafeRelativePath(key) ||
                ![value isKindOfClass:NSArray.class]) return;
            NSMutableArray* paths = [NSMutableArray arrayWithCapacity:kMaximumAnchorsPerDigest];
            for (id rawPath in (NSArray*)value) {
                if (paths.count >= kMaximumAnchorsPerDigest) break;
                if ([rawPath isKindOfClass:NSString.class] && SafeRelativePath(rawPath) &&
                    ![paths containsObject:rawPath]) [paths addObject:rawPath];
            }
            if (paths.count > 0) families[key] = paths;
        }];
        *familiesOut = families;
    }
    return result;
}

BOOL SaveAnchors(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                 NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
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
        @"families": families ?: @{},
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
    [NSFileManager.defaultManager removeItemAtURL:LegacyIndexURL(root) error:nil];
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

NSString* FamilyKeyForRelativePath(NSString* relative) {
    if (!SafeRelativePath(relative)) return nil;
    NSArray<NSString*>* components = relative.pathComponents;
    if (components.count < 2) return nil;
    NSString* key = [[components subarrayWithRange:NSMakeRange(1, components.count - 1)]
        componentsJoinedByString:@"/"];
    return SafeRelativePath(key) ? key : nil;
}

void AddFamilyAnchor(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
                     NSString* relative, uint64_t size) {
    if (size < kMinimumDeltaCloneBytes) return;
    NSString* family = FamilyKeyForRelativePath(relative);
    if (family == nil) return;
    NSMutableArray<NSString*>* paths = families[family];
    if (paths == nil) {
        paths = [NSMutableArray array];
        families[family] = paths;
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

BOOL ReadExactAt(int fd, void* buffer, size_t length, off_t offset) {
    auto* bytes = static_cast<unsigned char*>(buffer);
    size_t done = 0;
    while (done < length) {
        ssize_t count = pread(fd, bytes + done, length - done, offset + static_cast<off_t>(done));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return NO;
        done += static_cast<size_t>(count);
    }
    return YES;
}

BOOL WriteExactAt(int fd, const void* buffer, size_t length, off_t offset) {
    const auto* bytes = static_cast<const unsigned char*>(buffer);
    size_t done = 0;
    while (done < length) {
        ssize_t count = pwrite(fd, bytes + done, length - done, offset + static_cast<off_t>(done));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return NO;
        done += static_cast<size_t>(count);
    }
    return YES;
}

BOOL RegularFileSize(NSURL* url, uint64_t* sizeOut) {
    if (sizeOut != nullptr) *sizeOut = 0;
    struct stat st{};
    if (lstat(url.fileSystemRepresentation, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0)
        return NO;
    if (sizeOut != nullptr) *sizeOut = static_cast<uint64_t>(st.st_size);
    return YES;
}

double SampleSimilarity(NSURL* candidate, NSURL* original,
                        uint64_t candidateSize, uint64_t originalSize) {
    const uint64_t commonSize = std::min(candidateSize, originalSize);
    const uint64_t largerSize = std::max(candidateSize, originalSize);
    if (commonSize < kMinimumDeltaCloneBytes || largerSize == 0 ||
        static_cast<double>(commonSize) / static_cast<double>(largerSize) < 0.75) return 0.0;

    int candidateFD = open(candidate.fileSystemRepresentation, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    int originalFD = open(original.fileSystemRepresentation, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (candidateFD < 0 || originalFD < 0) {
        if (candidateFD >= 0) close(candidateFD);
        if (originalFD >= 0) close(originalFD);
        return 0.0;
    }

    std::array<unsigned char, kDeltaSampleBytes> left{};
    std::array<unsigned char, kDeltaSampleBytes> right{};
    const uint64_t sampleSpan = commonSize > kDeltaSampleBytes ? commonSize - kDeltaSampleBytes : 0;
    NSUInteger matching = 0;
    NSUInteger attempted = 0;
    for (NSUInteger i = 0; i < kDeltaSampleCount; ++i) {
        uint64_t offset = kDeltaSampleCount > 1 ? (sampleSpan * i) / (kDeltaSampleCount - 1) : 0;
        offset &= ~static_cast<uint64_t>(kDeltaSampleBytes - 1);
        const size_t length = static_cast<size_t>(std::min<uint64_t>(kDeltaSampleBytes, commonSize - offset));
        if (length == 0) continue;
        if (!ReadExactAt(candidateFD, left.data(), length, static_cast<off_t>(offset)) ||
            !ReadExactAt(originalFD, right.data(), length, static_cast<off_t>(offset))) continue;
        attempted += 1;
        if (std::memcmp(left.data(), right.data(), length) == 0) matching += 1;
    }
    close(candidateFD);
    close(originalFD);
    return attempted > 0 ? static_cast<double>(matching) / static_cast<double>(attempted) : 0.0;
}

NSURL* SimilarCandidate(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
                        NSString* currentRelative, uint64_t currentSize,
                        NSURL* root, NSURL* original) {
    NSString* family = FamilyKeyForRelativePath(currentRelative);
    NSMutableArray<NSString*>* paths = family != nil ? families[family] : nil;
    if (paths.count == 0) return nil;
    NSMutableIndexSet* stale = [NSMutableIndexSet indexSet];
    for (NSUInteger index = 0; index < paths.count; ++index) {
        NSString* relative = paths[index];
        if ([relative isEqualToString:currentRelative]) continue;
        NSURL* candidate = URLForRelativePath(relative, root);
        uint64_t candidateSize = 0;
        if (candidate == nil || !RegularFileSize(candidate, &candidateSize)) {
            [stale addIndex:index];
            continue;
        }
        if (candidateSize < kMinimumDeltaCloneBytes) continue;
        if (SampleSimilarity(candidate, original, candidateSize, currentSize) >= kMinimumDeltaSimilarity) {
            if (stale.count > 0) [paths removeObjectsAtIndexes:stale];
            return candidate;
        }
    }
    if (stale.count > 0) [paths removeObjectsAtIndexes:stale];
    if (paths.count == 0 && family != nil) [families removeObjectForKey:family];
    return nil;
}

BOOL ReplaceFileWithDeltaClone(NSURL* candidate, NSURL* original,
                               NSString* expectedDigest, uint64_t* sharedBytesOut) {
    if (sharedBytesOut != nullptr) *sharedBytesOut = 0;
    uint64_t candidateSize = 0;
    uint64_t originalSize = 0;
    if (!RegularFileSize(candidate, &candidateSize) || !RegularFileSize(original, &originalSize) ||
        originalSize < kMinimumDeltaCloneBytes) return NO;

    NSURL* parent = original.URLByDeletingLastPathComponent;
    NSString* temporaryName = [NSString stringWithFormat:@".%@.mosaic-delta-%@",
        original.lastPathComponent, NSUUID.UUID.UUIDString];
    NSURL* temporary = [parent URLByAppendingPathComponent:temporaryName];
    const char* candidatePath = candidate.fileSystemRepresentation;
    const char* originalPath = original.fileSystemRepresentation;
    const char* temporaryPath = temporary.fileSystemRepresentation;
    if (clonefile(candidatePath, temporaryPath, CLONE_NOFOLLOW | CLONE_NOOWNERCOPY) != 0) return NO;

    // The candidate may intentionally be read-only. Metadata is restored from
    // `original` only after all CoW writes complete.
    if (chmod(temporaryPath, S_IRUSR | S_IWUSR) != 0 ||
        truncate(temporaryPath, static_cast<off_t>(originalSize)) != 0) {
        unlink(temporaryPath);
        return NO;
    }

    int originalFD = open(originalPath, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    int temporaryFD = open(temporaryPath, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
    if (originalFD < 0 || temporaryFD < 0) {
        if (originalFD >= 0) close(originalFD);
        if (temporaryFD >= 0) close(temporaryFD);
        unlink(temporaryPath);
        return NO;
    }
    struct stat before{};
    if (fstat(originalFD, &before) != 0) {
        close(originalFD); close(temporaryFD); unlink(temporaryPath); return NO;
    }

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CC_SHA256_CTX sourceDigest{};
    CC_SHA256_Init(&sourceDigest);
#pragma clang diagnostic pop
    std::array<unsigned char, kDeltaWindowBytes> sourceBuffer{};
    std::array<unsigned char, kDeltaWindowBytes> cloneBuffer{};
    uint64_t sharedBytes = 0;
    BOOL ioOK = YES;
    for (uint64_t offset = 0; offset < originalSize && ioOK; offset += kDeltaWindowBytes) {
        const size_t length = static_cast<size_t>(std::min<uint64_t>(kDeltaWindowBytes, originalSize - offset));
        if (!ReadExactAt(originalFD, sourceBuffer.data(), length, static_cast<off_t>(offset)) ||
            !ReadExactAt(temporaryFD, cloneBuffer.data(), length, static_cast<off_t>(offset))) {
            ioOK = NO;
            break;
        }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        CC_SHA256_Update(&sourceDigest, sourceBuffer.data(), static_cast<CC_LONG>(length));
#pragma clang diagnostic pop

        for (size_t local = 0; local < length; local += kDeltaGranuleBytes) {
            const size_t granule = std::min(kDeltaGranuleBytes, length - local);
            const uint64_t absolute = offset + local;
            const size_t commonGranule = absolute < candidateSize
                ? static_cast<size_t>(std::min<uint64_t>(granule, candidateSize - absolute)) : 0;
            const BOOL equal = std::memcmp(sourceBuffer.data() + local,
                                           cloneBuffer.data() + local, granule) == 0;
            if (equal) {
                sharedBytes += commonGranule;
                continue;
            }
            if (!WriteExactAt(temporaryFD, sourceBuffer.data() + local, granule,
                              static_cast<off_t>(absolute))) {
                ioOK = NO;
                break;
            }
        }
    }

    unsigned char digest[CC_SHA256_DIGEST_LENGTH]{};
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CC_SHA256_Final(digest, &sourceDigest);
#pragma clang diagnostic pop
    struct stat after{};
    const BOOL sourceStable = fstat(originalFD, &after) == 0 && before.st_dev == after.st_dev &&
        before.st_ino == after.st_ino && before.st_size == after.st_size &&
        before.st_mtimespec.tv_sec == after.st_mtimespec.tv_sec &&
        before.st_mtimespec.tv_nsec == after.st_mtimespec.tv_nsec;
    if (ioOK) ioOK = fsync(temporaryFD) == 0;
    close(originalFD);
    close(temporaryFD);

    const NSString* observedDigest = HexDigest(digest, sizeof(digest));
    const double sharedFraction = originalSize > 0
        ? static_cast<double>(sharedBytes) / static_cast<double>(originalSize) : 0.0;
    if (!ioOK || !sourceStable || ![observedDigest isEqualToString:expectedDigest] ||
        sharedFraction < kMinimumDeltaSimilarity) {
        unlink(temporaryPath);
        return NO;
    }

    const copyfile_flags_t metadataFlags = COPYFILE_METADATA | COPYFILE_NOFOLLOW;
    if (copyfile(originalPath, temporaryPath, nullptr, metadataFlags) != 0 ||
        rename(temporaryPath, originalPath) != 0) {
        unlink(temporaryPath);
        return NO;
    }
    if (sharedBytesOut != nullptr) *sharedBytesOut = sharedBytes;
    return YES;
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
                    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families) {
    for (NSURL* file in RegularFilesInBundle(bundleURL)) {
        @autoreleasepool {
            uint64_t size = 0;
            NSString* digest = SHA256ForRegularFile(file, &size);
            if (digest == nil || size < kMinimumCloneBytes) continue;
            NSString* relative = RelativePathForURL(file, root);
            if (relative == nil) continue;
            AddAnchor(anchors, digest, relative);
            AddFamilyAnchor(families, relative, size);
        }
    }
}

void BootstrapExistingApplications(NSURL* root,
                                   NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                                   NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families) {
    NSArray* keys = @[NSURLIsDirectoryKey, NSURLIsSymbolicLinkKey];
    NSArray<NSURL*>* children = [NSFileManager.defaultManager contentsOfDirectoryAtURL:root
        includingPropertiesForKeys:keys options:NSDirectoryEnumerationSkipsHiddenFiles error:nil];
    for (NSURL* child in children) {
        NSDictionary* values = [child resourceValuesForKeys:keys error:nil];
        if (![values[NSURLIsDirectoryKey] boolValue] || [values[NSURLIsSymbolicLinkKey] boolValue] ||
            ![child.pathExtension.lowercaseString isEqualToString:@"app"]) continue;
        RegisterBundle(child, root, anchors, families);
    }
}
}  // namespace

@interface MOSAICCompactStorageResult ()
@property(nonatomic, readwrite) NSUInteger filesScanned;
@property(nonatomic, readwrite) NSUInteger eligibleFiles;
@property(nonatomic, readwrite) NSUInteger clonedFiles;
@property(nonatomic, readwrite) NSUInteger exactClonedFiles;
@property(nonatomic, readwrite) NSUInteger deltaClonedFiles;
@property(nonatomic, readwrite) NSUInteger hashFailures;
@property(nonatomic, readwrite) NSUInteger cloneFailures;
@property(nonatomic, readwrite) uint64_t logicalBytesScanned;
@property(nonatomic, readwrite) uint64_t eligibleBytes;
@property(nonatomic, readwrite) uint64_t estimatedSavedBytes;
@property(nonatomic, readwrite) uint64_t deltaSharedBytes;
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
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families = nil;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped, &families);
        if (families == nil) families = [NSMutableDictionary dictionary];
        if (!bootstrapped) BootstrapExistingApplications(applicationsRoot, anchors, families);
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

                BOOL compacted = NO;
                NSURL* candidate = VerifiedCandidate(anchors, digest, size, relative,
                                                     applicationsRoot, verified);
                if (candidate != nil) {
                    if (ReplaceFileWithClone(candidate, file)) {
                        result.clonedFiles += 1;
                        result.exactClonedFiles += 1;
                        result.estimatedSavedBytes += size;
                        verified[relative] = digest;
                        compacted = YES;
                    } else {
                        result.cloneFailures += 1;
                    }
                }
                if (!compacted && size >= kMinimumDeltaCloneBytes) {
                    NSURL* similar = SimilarCandidate(families, relative, size, applicationsRoot, file);
                    if (similar != nil) {
                        uint64_t sharedBytes = 0;
                        if (ReplaceFileWithDeltaClone(similar, file, digest, &sharedBytes)) {
                            result.clonedFiles += 1;
                            result.deltaClonedFiles += 1;
                            result.deltaSharedBytes += sharedBytes;
                            result.estimatedSavedBytes += sharedBytes;
                            verified[relative] = digest;
                        } else {
                            result.cloneFailures += 1;
                        }
                    }
                }
                AddAnchor(anchors, digest, relative);
                AddFamilyAnchor(families, relative, size);
            }
        }

        NSError* indexError = nil;
        if (!SaveAnchors(anchors, families, applicationsRoot, &indexError)) {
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
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families = nil;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped, &families);
        if (families == nil) families = [NSMutableDictionary dictionary];
        if (!bootstrapped) BootstrapExistingApplications(applicationsRoot, anchors, families);
        RegisterBundle(bundleURL, applicationsRoot, anchors, families);
        NSError* indexError = nil;
        saved = SaveAnchors(anchors, families, applicationsRoot, &indexError);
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
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families = nil;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped, &families);
        if (families == nil) families = [NSMutableDictionary dictionary];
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
        NSArray<NSString*>* familyKeys = families.allKeys.copy;
        for (NSString* family in familyKeys) {
            NSMutableArray<NSString*>* paths = families[family];
            NSIndexSet* owned = [paths indexesOfObjectsPassingTest:^BOOL(NSString* path,
                                                                         NSUInteger index,
                                                                         BOOL* stop) {
                (void)index;
                (void)stop;
                return [path isEqualToString:bundleRelative] || [path hasPrefix:prefix];
            }];
            if (owned.count > 0) [paths removeObjectsAtIndexes:owned];
            if (paths.count == 0) [families removeObjectForKey:family];
        }
        NSError* ignored = nil;
        SaveAnchors(anchors, families, applicationsRoot, &ignored);
    });
}

@end
