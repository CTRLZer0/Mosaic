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
constexpr NSUInteger kExactSampleCount = 4;
constexpr size_t kExactSampleBytes = 1024;
constexpr size_t kDeltaWindowBytes = 256 * 1024;
constexpr size_t kDeltaGranuleBytes = 16 * 1024;
constexpr double kMinimumDeltaSimilarity = 0.50;
NSString* const kIndexDirectoryName = @".mosaic-compact";
NSString* const kIndexFileName = @"index.plist";
NSString* const kLegacyIndexFileName = @"index-v1.plist";
constexpr NSInteger kIndexVersion = 4;

enum MOSAICCompactStorageErrorCode : NSInteger {
    MOSAICCompactStorageErrorInvalidRoot = 1,
    MOSAICCompactStorageErrorBundleOutsideRoot = 2,
    MOSAICCompactStorageErrorIndexWrite = 3,
    MOSAICCompactStorageErrorCancelled = 4,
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

NSString* SHA256ForRegularFile(NSURL* url, uint64_t* sizeOut, struct stat* stableStatOut) {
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
    if (stableStatOut != nullptr) *stableStatOut = after;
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
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>** familiesOut,
    NSMutableDictionary<NSString*, NSMutableDictionary*>** recordsOut,
    NSDate** lastMaintenanceOut) {
    if (bootstrapped != nullptr) *bootstrapped = NO;
    if (familiesOut != nullptr) *familiesOut = [NSMutableDictionary dictionary];
    if (recordsOut != nullptr) *recordsOut = [NSMutableDictionary dictionary];
    if (lastMaintenanceOut != nullptr) *lastMaintenanceOut = nil;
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
    if ((!legacy && version < 2) || (!legacy && version > kIndexVersion) ||
        (legacy && version != 1)) return [NSMutableDictionary dictionary];
    // v4 is the first catalog that guarantees metadata coverage for every
    // eligible regular file. Older catalogs remain readable, but receive one
    // cheap metadata bootstrap instead of trusting an incomplete digest index.
    if (bootstrapped != nullptr)
        *bootstrapped = !legacy && version >= 4 && [plist[@"bootstrapped"] boolValue];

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

    if (recordsOut != nullptr && version >= 3 && [plist[@"records"] isKindOfClass:NSDictionary.class]) {
        NSMutableDictionary* records = [NSMutableDictionary dictionary];
        [(NSDictionary*)plist[@"records"] enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL* stop) {
            (void)stop;
            if (![key isKindOfClass:NSString.class] || !SafeRelativePath(key) ||
                ![value isKindOfClass:NSDictionary.class]) return;
            NSDictionary* record = (NSDictionary*)value;
            if (![record[@"size"] isKindOfClass:NSNumber.class] ||
                ![record[@"device"] isKindOfClass:NSNumber.class] ||
                ![record[@"inode"] isKindOfClass:NSNumber.class]) return;
            NSString* digest = [record[@"digest"] isKindOfClass:NSString.class] ? record[@"digest"] : nil;
            if (digest != nil && digest.length != 64) return;
            records[key] = [record mutableCopy];
        }];
        *recordsOut = records;
    }
    if (lastMaintenanceOut != nullptr && [plist[@"lastMaintenanceAt"] isKindOfClass:NSDate.class])
        *lastMaintenanceOut = plist[@"lastMaintenanceAt"];
    return result;
}

BOOL SaveAnchors(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                 NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
                 NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
                 NSDate* lastMaintenanceAt, NSURL* root, NSError** error) {
    NSError* directoryError = nil;
    if (![NSFileManager.defaultManager createDirectoryAtURL:IndexDirectoryURL(root)
                                withIntermediateDirectories:YES
                                                 attributes:nil
                                                      error:&directoryError]) {
        if (error != nullptr) *error = directoryError;
        return NO;
    }
    NSMutableDictionary* plist = [@{
        @"version": @(kIndexVersion),
        @"bootstrapped": @YES,
        @"anchors": anchors,
        @"families": families ?: @{},
        @"records": records ?: @{},
    } mutableCopy];
    if (lastMaintenanceAt != nil) plist[@"lastMaintenanceAt"] = lastMaintenanceAt;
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

NSString* DigestForFile(NSURL* file, NSString* relative,
                        NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
                        uint64_t* sizeOut, BOOL* cacheHitOut);

NSURL* VerifiedCandidate(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                         NSString* digest, uint64_t size, NSString* currentRelative,
                         NSURL* root, NSMutableDictionary<NSString*, NSString*>* verified,
                         NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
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
            NSString* candidateDigest = DigestForFile(candidate, relative, records, &candidateSize, nullptr);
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

BOOL StableFileIdentityEqual(const struct stat& left, const struct stat& right) {
    return S_ISREG(left.st_mode) && S_ISREG(right.st_mode) &&
        left.st_dev == right.st_dev && left.st_ino == right.st_ino &&
        left.st_size == right.st_size &&
        left.st_mtimespec.tv_sec == right.st_mtimespec.tv_sec &&
        left.st_mtimespec.tv_nsec == right.st_mtimespec.tv_nsec &&
        left.st_ctimespec.tv_sec == right.st_ctimespec.tv_sec &&
        left.st_ctimespec.tv_nsec == right.st_ctimespec.tv_nsec;
}


BOOL RecordMatchesStat(NSDictionary* record, const struct stat& st) {
    if (![record isKindOfClass:NSDictionary.class] || !S_ISREG(st.st_mode) || st.st_size < 0) return NO;
    return [record[@"device"] unsignedLongLongValue] == static_cast<unsigned long long>(st.st_dev) &&
        [record[@"inode"] unsignedLongLongValue] == static_cast<unsigned long long>(st.st_ino) &&
        [record[@"size"] unsignedLongLongValue] == static_cast<unsigned long long>(st.st_size) &&
        [record[@"mtimeSec"] longLongValue] == static_cast<long long>(st.st_mtimespec.tv_sec) &&
        [record[@"mtimeNsec"] longLongValue] == static_cast<long long>(st.st_mtimespec.tv_nsec) &&
        [record[@"ctimeSec"] longLongValue] == static_cast<long long>(st.st_ctimespec.tv_sec) &&
        [record[@"ctimeNsec"] longLongValue] == static_cast<long long>(st.st_ctimespec.tv_nsec);
}

NSMutableDictionary* MetadataRecord(const struct stat& st) {
    if (!S_ISREG(st.st_mode) || st.st_size < 0) return nil;
    return [@{
        @"device": @((unsigned long long)st.st_dev),
        @"inode": @((unsigned long long)st.st_ino),
        @"size": @((unsigned long long)st.st_size),
        @"mtimeSec": @((long long)st.st_mtimespec.tv_sec),
        @"mtimeNsec": @((long long)st.st_mtimespec.tv_nsec),
        @"ctimeSec": @((long long)st.st_ctimespec.tv_sec),
        @"ctimeNsec": @((long long)st.st_ctimespec.tv_nsec),
    } mutableCopy];
}

NSMutableDictionary* DigestRecord(const struct stat& st, NSString* digest) {
    if (digest.length != 64) return nil;
    NSMutableDictionary* record = MetadataRecord(st);
    if (record == nil) return nil;
    record[@"digest"] = digest;
    return record;
}

NSMutableDictionary* EnsureMetadataRecord(NSURL* file, NSString* relative,
                                          NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
                                          struct stat* statOut, BOOL* cacheHitOut) {
    if (cacheHitOut != nullptr) *cacheHitOut = NO;
    struct stat st{};
    if (lstat(file.fileSystemRepresentation, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0)
        return nil;
    if (statOut != nullptr) *statOut = st;
    NSMutableDictionary* existing = relative.length > 0 ? records[relative] : nil;
    if (existing != nil && RecordMatchesStat(existing, st)) {
        if (cacheHitOut != nullptr) *cacheHitOut = YES;
        return existing;
    }
    NSMutableDictionary* record = MetadataRecord(st);
    if (record != nil && relative.length > 0) records[relative] = record;
    return record;
}

NSString* DigestForFile(NSURL* file, NSString* relative,
                        NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
                        uint64_t* sizeOut, BOOL* cacheHitOut) {
    if (sizeOut != nullptr) *sizeOut = 0;
    if (cacheHitOut != nullptr) *cacheHitOut = NO;
    struct stat current{};
    if (lstat(file.fileSystemRepresentation, &current) != 0 || !S_ISREG(current.st_mode) ||
        current.st_size < 0) return nil;
    NSDictionary* cached = relative.length > 0 ? records[relative] : nil;
    NSString* cachedDigest = [cached[@"digest"] isKindOfClass:NSString.class] ? cached[@"digest"] : nil;
    if (cachedDigest.length == 64 && RecordMatchesStat(cached, current)) {
        if (sizeOut != nullptr) *sizeOut = static_cast<uint64_t>(current.st_size);
        if (cacheHitOut != nullptr) *cacheHitOut = YES;
        return cachedDigest;
    }

    struct stat stable{};
    uint64_t size = 0;
    NSString* digest = SHA256ForRegularFile(file, &size, &stable);
    if (digest == nil) return nil;
    if (relative.length > 0) {
        NSMutableDictionary* replacement = DigestRecord(stable, digest);
        NSString* sample = RecordMatchesStat(cached, stable) &&
            [cached[@"sampleDigest"] isKindOfClass:NSString.class] ? cached[@"sampleDigest"] : nil;
        if (sample.length == 64) replacement[@"sampleDigest"] = sample;
        records[relative] = replacement;
    }
    if (sizeOut != nullptr) *sizeOut = size;
    return digest;
}

NSString* ExactSampleDigestForFile(NSURL* file, NSString* relative, uint64_t expectedSize,
                                   NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
                                   uint64_t* sampledBytesOut) {
    NSMutableDictionary* record = relative.length > 0 ? records[relative] : nil;
    struct stat before{};
    if (lstat(file.fileSystemRepresentation, &before) != 0 || !S_ISREG(before.st_mode) ||
        before.st_size < 0 || static_cast<uint64_t>(before.st_size) != expectedSize ||
        (record != nil && !RecordMatchesStat(record, before))) return nil;
    NSString* cached = [record[@"sampleDigest"] isKindOfClass:NSString.class]
        ? record[@"sampleDigest"] : nil;
    if (cached.length == 64) return cached;

    int fd = open(file.fileSystemRepresentation, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return nil;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CC_SHA256_CTX context{};
    CC_SHA256_Init(&context);
    CC_SHA256_Update(&context, &expectedSize, sizeof(expectedSize));
#pragma clang diagnostic pop
    std::array<unsigned char, kExactSampleBytes> buffer{};
    const uint64_t span = expectedSize > kExactSampleBytes ? expectedSize - kExactSampleBytes : 0;
    BOOL ok = YES;
    for (NSUInteger i = 0; i < kExactSampleCount; ++i) {
        uint64_t offset = kExactSampleCount > 1 ? (span * i) / (kExactSampleCount - 1) : 0;
        offset &= ~static_cast<uint64_t>(kExactSampleBytes - 1);
        const size_t length = static_cast<size_t>(
            std::min<uint64_t>(kExactSampleBytes, expectedSize - offset));
        if (length == 0 || !ReadExactAt(fd, buffer.data(), length, static_cast<off_t>(offset))) {
            ok = NO;
            break;
        }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        CC_SHA256_Update(&context, &offset, sizeof(offset));
        CC_SHA256_Update(&context, buffer.data(), static_cast<CC_LONG>(length));
#pragma clang diagnostic pop
        if (sampledBytesOut != nullptr) *sampledBytesOut += length;
    }
    struct stat after{};
    ok = ok && fstat(fd, &after) == 0 && StableFileIdentityEqual(before, after);
    close(fd);
    if (!ok) return nil;
    unsigned char digest[CC_SHA256_DIGEST_LENGTH]{};
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CC_SHA256_Final(digest, &context);
#pragma clang diagnostic pop
    NSString* value = HexDigest(digest, sizeof(digest));
    if (record != nil && RecordMatchesStat(record, after)) record[@"sampleDigest"] = value;
    return value;
}

void AddSizePath(NSMutableDictionary<NSNumber*, NSMutableArray<NSString*>*>* sizes,
                 NSString* relative, uint64_t size) {
    if (sizes == nil || !SafeRelativePath(relative) || size < kMinimumCloneBytes) return;
    NSNumber* key = @(size);
    NSMutableArray<NSString*>* paths = sizes[key];
    if (paths == nil) {
        paths = [NSMutableArray array];
        sizes[key] = paths;
    }
    if (![paths containsObject:relative]) [paths addObject:relative];
}

NSMutableDictionary<NSNumber*, NSMutableArray<NSString*>*>* BuildSizeIndex(
    NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
    NSMutableDictionary* sizes = [NSMutableDictionary dictionary];
    for (NSString* relative in records) {
        NSDictionary* record = records[relative];
        const uint64_t size = [record[@"size"] unsignedLongLongValue];
        AddSizePath(sizes, relative, size);
    }
    return sizes;
}

NSString* SampleIndexKey(uint64_t size, NSString* sampleDigest) {
    if (sampleDigest.length != 64) return nil;
    return [NSString stringWithFormat:@"%llu:%@", (unsigned long long)size, sampleDigest];
}

void AddSamplePath(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* samples,
                   NSString* relative, uint64_t size, NSString* sampleDigest) {
    NSString* key = SampleIndexKey(size, sampleDigest);
    if (samples == nil || key == nil || !SafeRelativePath(relative)) return;
    NSMutableArray<NSString*>* paths = samples[key];
    if (paths == nil) {
        paths = [NSMutableArray array];
        samples[key] = paths;
    }
    if (![paths containsObject:relative]) [paths addObject:relative];
}

NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* BuildSampleIndex(
    NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
    NSMutableDictionary* samples = [NSMutableDictionary dictionary];
    for (NSString* relative in records) {
        NSDictionary* record = records[relative];
        NSString* sample = [record[@"sampleDigest"] isKindOfClass:NSString.class]
            ? record[@"sampleDigest"] : nil;
        AddSamplePath(samples, relative, [record[@"size"] unsignedLongLongValue], sample);
    }
    return samples;
}

void MaterializeSampleBucket(
    uint64_t size, NSURL* root,
    NSMutableDictionary<NSNumber*, NSMutableArray<NSString*>*>* sizes,
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* samples,
    NSMutableSet<NSNumber*>* materializedSizes,
    NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
    uint64_t* sampledBytesOut) {
    NSNumber* sizeKey = @(size);
    if ([materializedSizes containsObject:sizeKey]) return;
    for (NSString* relative in sizes[sizeKey]) {
        NSURL* file = URLForRelativePath(relative, root);
        if (file == nil) continue;
        NSString* sample = ExactSampleDigestForFile(file, relative, size, records, sampledBytesOut);
        AddSamplePath(samples, relative, size, sample);
    }
    [materializedSizes addObject:sizeKey];
}

NSURL* ExactCandidateBySize(
    NSURL* original, NSString* currentRelative, uint64_t size, NSURL* root,
    NSMutableDictionary<NSNumber*, NSMutableArray<NSString*>*>* sizes,
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* samples,
    NSMutableSet<NSNumber*>* materializedSizes,
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
    NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
    NSMutableDictionary<NSString*, NSString*>* verified,
    NSString** digestOut, uint64_t* fullHashBytesOut, uint64_t* sampledBytesOut) {
    if (digestOut != nullptr) *digestOut = nil;
    NSMutableDictionary* currentRecord = records[currentRelative];
    NSString* cachedDigest = [currentRecord[@"digest"] isKindOfClass:NSString.class]
        ? currentRecord[@"digest"] : nil;
    if (cachedDigest.length == 64) {
        NSURL* cachedCandidate = VerifiedCandidate(anchors, cachedDigest, size, currentRelative,
                                                   root, verified, records);
        if (cachedCandidate != nil) {
            if (digestOut != nullptr) *digestOut = cachedDigest;
            return cachedCandidate;
        }
    }

    NSArray<NSString*>* sizePaths = sizes[@(size)];
    if (sizePaths.count < 2) return nil;
    NSNumber* sizeKey = @(size);
    if ([materializedSizes containsObject:sizeKey]) {
        NSString* lateSample = ExactSampleDigestForFile(original, currentRelative, size, records,
                                                         sampledBytesOut);
        AddSamplePath(samples, currentRelative, size, lateSample);
    } else {
        MaterializeSampleBucket(size, root, sizes, samples, materializedSizes, records, sampledBytesOut);
    }
    NSString* currentSample = [records[currentRelative][@"sampleDigest"] isKindOfClass:NSString.class]
        ? records[currentRelative][@"sampleDigest"] : nil;
    if (currentSample.length != 64) return nil;
    NSArray<NSString*>* paths = samples[SampleIndexKey(size, currentSample)];
    if (paths.count < 2) return nil;

    NSString* currentDigest = cachedDigest;
    for (NSString* relative in paths) {
        if ([relative isEqualToString:currentRelative]) continue;
        NSURL* candidate = URLForRelativePath(relative, root);
        NSMutableDictionary* candidateRecord = records[relative];
        struct stat candidateStat{};
        if (candidate == nil || candidateRecord == nil ||
            lstat(candidate.fileSystemRepresentation, &candidateStat) != 0 ||
            !RecordMatchesStat(candidateRecord, candidateStat) ||
            static_cast<uint64_t>(candidateStat.st_size) != size) continue;
        if (currentDigest.length != 64) {
            uint64_t currentSize = 0;
            BOOL cacheHit = NO;
            currentDigest = DigestForFile(original, currentRelative, records, &currentSize, &cacheHit);
            if (currentDigest.length != 64 || currentSize != size) return nil;
            if (!cacheHit && fullHashBytesOut != nullptr) *fullHashBytesOut += currentSize;
        }
        uint64_t candidateSize = 0;
        BOOL candidateCacheHit = NO;
        NSString* candidateDigest = DigestForFile(candidate, relative, records,
                                                  &candidateSize, &candidateCacheHit);
        if (!candidateCacheHit && candidateDigest.length == 64 && fullHashBytesOut != nullptr)
            *fullHashBytesOut += candidateSize;
        if (candidateSize != size || ![candidateDigest isEqualToString:currentDigest]) continue;
        AddAnchor(anchors, currentDigest, relative);
        verified[relative] = currentDigest;
        if (digestOut != nullptr) *digestOut = currentDigest;
        return candidate;
    }
    if (digestOut != nullptr && currentDigest.length == 64) *digestOut = currentDigest;
    return nil;
}

NSDictionary* CurrentSharingRecord(NSURL* file, NSString* relative,
                                   NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
    NSDictionary* record = relative.length > 0 ? records[relative] : nil;
    NSString* mode = [record[@"sharingMode"] isKindOfClass:NSString.class] ? record[@"sharingMode"] : nil;
    NSString* exactGroup = [record[@"exactGroup"] isKindOfClass:NSString.class] ? record[@"exactGroup"] : nil;
    const BOOL hasSharing = exactGroup.length > 0 || [record[@"deltaAnchor"] boolValue] ||
        (([mode isEqualToString:@"exact"] || [mode isEqualToString:@"delta"]) &&
         [record[@"sharedBytes"] unsignedLongLongValue] > 0);
    if (!hasSharing) return nil;
    struct stat st{};
    if (lstat(file.fileSystemRepresentation, &st) != 0 || !RecordMatchesStat(record, st)) return nil;
    return record;
}

NSString* EnsureExactGroup(NSString* sourceRelative,
                           NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
    NSMutableDictionary* source = sourceRelative.length > 0 ? records[sourceRelative] : nil;
    if (source == nil) return nil;
    NSString* group = [source[@"exactGroup"] isKindOfClass:NSString.class] ? source[@"exactGroup"] : nil;
    if (group.length == 0) {
        group = NSUUID.UUID.UUIDString;
        source[@"exactGroup"] = group;
    }
    return group;
}

void MarkSharingRecord(NSURL* file, NSString* relative, NSString* digest,
                       NSString* mode, uint64_t sharedBytes, NSString* sourceRelative,
                       NSString* exactGroup,
                       NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
    if (relative.length == 0 || digest.length != 64 || sharedBytes == 0) return;
    struct stat st{};
    if (lstat(file.fileSystemRepresentation, &st) != 0 || !S_ISREG(st.st_mode)) return;
    NSString* sample = [records[relative][@"sampleDigest"] isKindOfClass:NSString.class]
        ? records[relative][@"sampleDigest"] : nil;
    NSMutableDictionary* record = DigestRecord(st, digest);
    if (record == nil) return;
    if (sample.length == 64) record[@"sampleDigest"] = sample;
    record[@"sharingMode"] = mode;
    record[@"sharedBytes"] = @(sharedBytes);
    if (sourceRelative.length > 0) record[@"source"] = sourceRelative;
    if (exactGroup.length > 0) record[@"exactGroup"] = exactGroup;
    records[relative] = record;
}

double SampleSimilarity(NSURL* candidate, NSURL* original,
                        uint64_t candidateSize, uint64_t originalSize,
                        uint64_t* sampledBytesOut) {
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
        if (sampledBytesOut != nullptr) *sampledBytesOut += static_cast<uint64_t>(length) * 2;
        attempted += 1;
        if (std::memcmp(left.data(), right.data(), length) == 0) matching += 1;
    }
    close(candidateFD);
    close(originalFD);
    return attempted > 0 ? static_cast<double>(matching) / static_cast<double>(attempted) : 0.0;
}

NSURL* SimilarCandidate(NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
                        NSString* currentRelative, uint64_t currentSize,
                        NSURL* root, NSURL* original, uint64_t* sampledBytesOut) {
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
        if (SampleSimilarity(candidate, original, candidateSize, currentSize, sampledBytesOut) >=
            kMinimumDeltaSimilarity) {
            if (stale.count > 0) [paths removeObjectsAtIndexes:stale];
            return candidate;
        }
    }
    if (stale.count > 0) [paths removeObjectsAtIndexes:stale];
    if (paths.count == 0 && family != nil) [families removeObjectForKey:family];
    return nil;
}

BOOL ReplaceFileWithDeltaClone(NSURL* candidate, NSURL* original,
                               NSString* expectedDigest, NSString** digestOut,
                               uint64_t* sharedBytesOut, uint64_t* hashedBytesOut) {
    if (digestOut != nullptr) *digestOut = nil;
    if (sharedBytesOut != nullptr) *sharedBytesOut = 0;
    if (hashedBytesOut != nullptr) *hashedBytesOut = 0;
    uint64_t candidateSize = 0;
    uint64_t originalSize = 0;
    struct stat candidateBefore{};
    if (!RegularFileSize(candidate, &candidateSize) || !RegularFileSize(original, &originalSize) ||
        lstat(candidate.fileSystemRepresentation, &candidateBefore) != 0 ||
        !S_ISREG(candidateBefore.st_mode) || originalSize < kMinimumDeltaCloneBytes) return NO;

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
    const BOOL sourceStable = fstat(originalFD, &after) == 0 && StableFileIdentityEqual(before, after);
    if (ioOK) ioOK = fsync(temporaryFD) == 0;
    close(originalFD);
    close(temporaryFD);

    NSString* observedDigest = HexDigest(digest, sizeof(digest));
    if (hashedBytesOut != nullptr && sourceStable) *hashedBytesOut = originalSize;
    const double sharedFraction = originalSize > 0
        ? static_cast<double>(sharedBytes) / static_cast<double>(originalSize) : 0.0;
    const BOOL digestMatches = expectedDigest.length != 64 ||
        [observedDigest isEqualToString:expectedDigest];
    if (!ioOK || !sourceStable || !digestMatches || sharedFraction < kMinimumDeltaSimilarity) {
        unlink(temporaryPath);
        return NO;
    }

    const copyfile_flags_t metadataFlags = COPYFILE_METADATA | COPYFILE_NOFOLLOW;
    struct stat candidateAfter{};
    if (copyfile(originalPath, temporaryPath, nullptr, metadataFlags) != 0 ||
        lstat(candidatePath, &candidateAfter) != 0 ||
        !StableFileIdentityEqual(candidateBefore, candidateAfter) ||
        rename(temporaryPath, originalPath) != 0) {
        unlink(temporaryPath);
        return NO;
    }
    if (digestOut != nullptr) *digestOut = observedDigest;
    if (sharedBytesOut != nullptr) *sharedBytesOut = sharedBytes;
    return YES;
}

BOOL ReplaceFileWithClone(NSURL* candidate, NSURL* original,
                          NSDictionary* expectedCandidateRecord,
                          NSDictionary* expectedOriginalRecord) {
    struct stat candidateBefore{};
    struct stat originalBefore{};
    if (lstat(candidate.fileSystemRepresentation, &candidateBefore) != 0 ||
        lstat(original.fileSystemRepresentation, &originalBefore) != 0 ||
        !RecordMatchesStat(expectedCandidateRecord, candidateBefore) ||
        !RecordMatchesStat(expectedOriginalRecord, originalBefore)) return NO;

    NSURL* parent = original.URLByDeletingLastPathComponent;
    NSString* temporaryName = [NSString stringWithFormat:@".%@.mosaic-clone-%@",
        original.lastPathComponent, NSUUID.UUID.UUIDString];
    NSURL* temporary = [parent URLByAppendingPathComponent:temporaryName];
    const char* candidatePath = candidate.fileSystemRepresentation;
    const char* originalPath = original.fileSystemRepresentation;
    const char* temporaryPath = temporary.fileSystemRepresentation;

    if (clonefile(candidatePath, temporaryPath, CLONE_NOFOLLOW | CLONE_NOOWNERCOPY) != 0) return NO;
    const copyfile_flags_t metadataFlags = COPYFILE_METADATA | COPYFILE_NOFOLLOW;
    if (copyfile(originalPath, temporaryPath, nullptr, metadataFlags) != 0) {
        unlink(temporaryPath);
        return NO;
    }

    struct stat candidateAfter{};
    struct stat originalAfter{};
    if (lstat(candidatePath, &candidateAfter) != 0 || lstat(originalPath, &originalAfter) != 0 ||
        !StableFileIdentityEqual(candidateBefore, candidateAfter) ||
        !StableFileIdentityEqual(originalBefore, originalAfter) ||
        rename(temporaryPath, originalPath) != 0) {
        unlink(temporaryPath);
        return NO;
    }
    return YES;
}

BOOL IsUUIDString(NSString* value) {
    if (value.length != 36) return NO;
    for (NSUInteger i = 0; i < 36; ++i) {
        const unichar ch = [value characterAtIndex:i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (ch != '-') return NO;
            continue;
        }
        const BOOL isHex = (ch >= '0' && ch <= '9') ||
                           (ch >= 'a' && ch <= 'f') ||
                           (ch >= 'A' && ch <= 'F');
        if (!isHex) return NO;
    }
    return YES;
}

BOOL IsCompactTemporaryFilename(NSString* name) {
    if (![name isKindOfClass:NSString.class] || ![name hasPrefix:@"."]) return NO;
    for (NSString* marker in @[ @".mosaic-clone-", @".mosaic-delta-" ]) {
        const NSRange range = [name rangeOfString:marker options:NSBackwardsSearch];
        if (range.location == NSNotFound || range.location <= 1) continue;
        NSString* suffix = [name substringFromIndex:NSMaxRange(range)];
        if (IsUUIDString(suffix)) return YES;
    }
    return NO;
}

void SweepInterruptedCompactTemporaries(NSURL* bundleURL) {
    NSArray* keys = @[NSURLIsRegularFileKey, NSURLIsDirectoryKey, NSURLIsSymbolicLinkKey];
    NSDirectoryEnumerator<NSURL*>* enumerator = [NSFileManager.defaultManager
        enumeratorAtURL:bundleURL includingPropertiesForKeys:keys options:0
        errorHandler:^BOOL(NSURL* url, NSError* error) {
            (void)url;
            (void)error;
            return YES;
        }];
    for (NSURL* url in enumerator) {
        @autoreleasepool {
            NSDictionary* values = [url resourceValuesForKeys:keys error:nil];
            if ([values[NSURLIsSymbolicLinkKey] boolValue]) {
                if ([values[NSURLIsDirectoryKey] boolValue]) [enumerator skipDescendants];
                continue;
            }
            if (![values[NSURLIsRegularFileKey] boolValue] ||
                !IsCompactTemporaryFilename(url.lastPathComponent)) continue;
            struct stat st{};
            if (lstat(url.fileSystemRepresentation, &st) == 0 && S_ISREG(st.st_mode)) {
                unlink(url.fileSystemRepresentation);
            }
        }
    }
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
        if ([values[NSURLIsRegularFileKey] boolValue] &&
            !IsCompactTemporaryFilename(url.lastPathComponent)) [files addObject:url];
    }
    return files;
}

void RegisterBundle(NSURL* bundleURL, NSURL* root,
                    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
                    NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
    // Registration is deliberately metadata-only. Full payload hashes are
    // computed lazily only when size/sample filters identify a real sharing
    // candidate. This keeps first-run/index migration proportional to inode
    // count instead of total application bytes.
    for (NSURL* file in RegularFilesInBundle(bundleURL)) {
        @autoreleasepool {
            NSString* relative = RelativePathForURL(file, root);
            if (relative == nil) continue;
            struct stat st{};
            NSMutableDictionary* record = EnsureMetadataRecord(file, relative, records, &st, nullptr);
            if (record == nil || st.st_size < 0) continue;
            const uint64_t size = static_cast<uint64_t>(st.st_size);
            if (size < kMinimumCloneBytes) continue;
            NSString* digest = [record[@"digest"] isKindOfClass:NSString.class] ? record[@"digest"] : nil;
            if (digest.length == 64) AddAnchor(anchors, digest, relative);
            AddFamilyAnchor(families, relative, size);
        }
    }
}

void BootstrapExistingApplications(NSURL* root,
                                   NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                                   NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
                                   NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
    NSArray* keys = @[NSURLIsDirectoryKey, NSURLIsSymbolicLinkKey];
    NSArray<NSURL*>* children = [NSFileManager.defaultManager contentsOfDirectoryAtURL:root
        includingPropertiesForKeys:keys options:NSDirectoryEnumerationSkipsHiddenFiles error:nil];
    for (NSURL* child in children) {
        NSDictionary* values = [child resourceValuesForKeys:keys error:nil];
        if (![values[NSURLIsDirectoryKey] boolValue] || [values[NSURLIsSymbolicLinkKey] boolValue] ||
            ![child.pathExtension.lowercaseString isEqualToString:@"app"]) continue;
        RegisterBundle(child, root, anchors, families, records);
    }
}
}  // namespace

@interface MOSAICCompactStorageResult ()
@property(nonatomic, readwrite) NSUInteger filesScanned;
@property(nonatomic, readwrite) NSUInteger eligibleFiles;
@property(nonatomic, readwrite) NSUInteger clonedFiles;
@property(nonatomic, readwrite) NSUInteger exactClonedFiles;
@property(nonatomic, readwrite) NSUInteger deltaClonedFiles;
@property(nonatomic, readwrite) NSUInteger reusedCompactedFiles;
@property(nonatomic, readwrite) NSUInteger bundlesScanned;
@property(nonatomic, readwrite) NSUInteger bundlesCompacted;
@property(nonatomic, readwrite) NSUInteger hashFailures;
@property(nonatomic, readwrite) NSUInteger cloneFailures;
@property(nonatomic, readwrite) uint64_t logicalBytesScanned;
@property(nonatomic, readwrite) uint64_t eligibleBytes;
@property(nonatomic, readwrite) uint64_t fullHashBytes;
@property(nonatomic, readwrite) uint64_t sampledBytes;
@property(nonatomic, readwrite) uint64_t estimatedSavedBytes;
@property(nonatomic, readwrite) uint64_t deltaSharedBytes;
@end

@implementation MOSAICCompactStorageResult
@end

@interface MOSAICCompactStorageStatistics ()
@property(nonatomic, readwrite) NSUInteger indexedFiles;
@property(nonatomic, readwrite) NSUInteger exactSharedFiles;
@property(nonatomic, readwrite) NSUInteger deltaSharedFiles;
@property(nonatomic, readwrite) uint64_t logicalBytes;
@property(nonatomic, readwrite) uint64_t estimatedSavedBytes;
@property(nonatomic, readwrite) uint64_t exactSavedBytes;
@property(nonatomic, readwrite) uint64_t deltaSavedBytes;
@property(nonatomic, strong, readwrite, nullable) NSDate* lastMaintenanceAt;
@end

@implementation MOSAICCompactStorageStatistics
@end

namespace {
void CountSharingRecord(NSDictionary* record, MOSAICCompactStorageResult* result) {
    if (record == nil || result == nil) return;
    // CurrentSharingRecord already validated both the filesystem fingerprint and
    // the presence of a compact-storage role. Anchor records are real reusable
    // state too, even though they do not themselves carry sharedBytes.
    result.reusedCompactedFiles += 1;
}

void CompactBundleWithCatalog(
    NSURL* bundleURL, NSURL* root,
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
    NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
    NSMutableDictionary<NSNumber*, NSMutableArray<NSString*>*>* sizes,
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* samples,
    NSMutableSet<NSNumber*>* materializedSizes,
    NSMutableDictionary<NSString*, NSString*>* verified,
    MOSAICCompactStorageResult* result,
    BOOL (^ _Nullable shouldContinue)(void),
    BOOL* _Nullable cancelledOut) {
    if (cancelledOut != nullptr) *cancelledOut = NO;
    if (bundleURL == nil || result == nil) return;
    SweepInterruptedCompactTemporaries(bundleURL);
    const NSUInteger beforeShared = result.clonedFiles + result.reusedCompactedFiles;
    result.bundlesScanned += 1;

    for (NSURL* file in RegularFilesInBundle(bundleURL)) {
        if (shouldContinue != nil && !shouldContinue()) {
            if (cancelledOut != nullptr) *cancelledOut = YES;
            break;
        }
        @autoreleasepool {
            result.filesScanned += 1;
            NSString* relative = RelativePathForURL(file, root);
            if (relative == nil) {
                result.hashFailures += 1;
                continue;
            }

            struct stat st{};
            BOOL metadataCacheHit = NO;
            NSMutableDictionary* record = EnsureMetadataRecord(file, relative, records, &st,
                                                                &metadataCacheHit);
            if (record == nil || st.st_size < 0) {
                result.hashFailures += 1;
                continue;
            }
            (void)metadataCacheHit;
            const uint64_t size = static_cast<uint64_t>(st.st_size);
            result.logicalBytesScanned += size;
            if (size < kMinimumCloneBytes) continue;
            result.eligibleFiles += 1;
            result.eligibleBytes += size;

            // Metadata indexes are cheap to maintain and make all expensive
            // payload reads demand-driven. An exact hash is attempted only
            // when another file has the same size and matching samples; delta
            // reads are attempted only within the same relative-path family.
            AddSizePath(sizes, relative, size);
            AddFamilyAnchor(families, relative, size);
            NSString* digest = [record[@"digest"] isKindOfClass:NSString.class]
                ? record[@"digest"] : nil;

            // A hard-link set already shares physical storage. Keep its inode
            // topology intact while allowing it to seed later lazy candidates.
            if (st.st_nlink > 1) {
                if (digest.length == 64) {
                    AddAnchor(anchors, digest, relative);
                    verified[relative] = digest;
                }
                continue;
            }

            NSDictionary* sharing = CurrentSharingRecord(file, relative, records);
            if (sharing != nil) {
                CountSharingRecord(sharing, result);
                if (digest.length == 64) {
                    AddAnchor(anchors, digest, relative);
                    verified[relative] = digest;
                }
                continue;
            }

            BOOL compacted = NO;
            NSString* exactDigest = nil;
            uint64_t exactHashBytes = 0;
            uint64_t exactSampledBytes = 0;
            NSURL* candidate = ExactCandidateBySize(file, relative, size, root, sizes, samples,
                                                     materializedSizes, anchors, records, verified,
                                                     &exactDigest,
                                                     &exactHashBytes, &exactSampledBytes);
            result.fullHashBytes += exactHashBytes;
            result.sampledBytes += exactSampledBytes;
            if (exactDigest.length == 64) digest = exactDigest;
            if (candidate != nil && digest.length == 64) {
                NSString* sourceRelative = RelativePathForURL(candidate, root);
                if (ReplaceFileWithClone(candidate, file, records[sourceRelative], records[relative])) {
                    result.clonedFiles += 1;
                    result.exactClonedFiles += 1;
                    result.estimatedSavedBytes += size;
                    NSString* exactGroup = EnsureExactGroup(sourceRelative, records);
                    MarkSharingRecord(file, relative, digest, @"exact", size, sourceRelative,
                                      exactGroup, records);
                    verified[relative] = digest;
                    compacted = YES;
                } else {
                    result.cloneFailures += 1;
                }
            }

            if (!compacted && size >= kMinimumDeltaCloneBytes) {
                uint64_t deltaSampledBytes = 0;
                NSURL* similar = SimilarCandidate(families, relative, size, root, file,
                                                   &deltaSampledBytes);
                result.sampledBytes += deltaSampledBytes;
                if (similar != nil) {
                    NSString* sourceRelative = RelativePathForURL(similar, root);
                    NSString* observedDigest = nil;
                    uint64_t sharedBytes = 0;
                    uint64_t deltaHashBytes = 0;
                    if (ReplaceFileWithDeltaClone(similar, file, digest, &observedDigest,
                                                  &sharedBytes, &deltaHashBytes)) {
                        result.fullHashBytes += deltaHashBytes;
                        digest = observedDigest;
                        result.clonedFiles += 1;
                        result.deltaClonedFiles += 1;
                        result.deltaSharedBytes += sharedBytes;
                        result.estimatedSavedBytes += sharedBytes;
                        MarkSharingRecord(file, relative, digest, @"delta", sharedBytes,
                                          sourceRelative, nil, records);
                        NSMutableDictionary* sourceRecord = sourceRelative.length > 0
                            ? records[sourceRelative] : nil;
                        if (sourceRecord != nil) sourceRecord[@"deltaAnchor"] = @YES;
                        verified[relative] = digest;
                        compacted = YES;
                    } else {
                        result.fullHashBytes += deltaHashBytes;
                        result.cloneFailures += 1;
                    }
                }
            }
            if (digest.length == 64) AddAnchor(anchors, digest, relative);
        }
    }
    if (result.clonedFiles + result.reusedCompactedFiles > beforeShared)
        result.bundlesCompacted += 1;
}

void PruneCatalog(NSURL* root,
                  NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
                  NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
                  NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
    for (NSString* relative in records.allKeys.copy) {
        NSURL* file = URLForRelativePath(relative, root);
        struct stat st{};
        if (file == nil || lstat(file.fileSystemRepresentation, &st) != 0 ||
            !RecordMatchesStat(records[relative], st)) [records removeObjectForKey:relative];
    }
    for (NSString* digest in anchors.allKeys.copy) {
        NSMutableArray<NSString*>* paths = anchors[digest];
        NSIndexSet* stale = [paths indexesOfObjectsPassingTest:^BOOL(NSString* path, NSUInteger i, BOOL* stop) {
            (void)i; (void)stop;
            NSDictionary* record = records[path];
            NSString* recordDigest = [record[@"digest"] isKindOfClass:NSString.class] ? record[@"digest"] : nil;
            return record == nil || ![recordDigest isEqualToString:digest];
        }];
        if (stale.count > 0) [paths removeObjectsAtIndexes:stale];
        if (paths.count == 0) [anchors removeObjectForKey:digest];
    }
    for (NSString* family in families.allKeys.copy) {
        NSMutableArray<NSString*>* paths = families[family];
        NSIndexSet* stale = [paths indexesOfObjectsPassingTest:^BOOL(NSString* path, NSUInteger i, BOOL* stop) {
            (void)i; (void)stop;
            NSDictionary* record = records[path];
            const uint64_t size = [record[@"size"] unsignedLongLongValue];
            return record == nil || size < kMinimumDeltaCloneBytes ||
                ![FamilyKeyForRelativePath(path) isEqualToString:family];
        }];
        if (stale.count > 0) [paths removeObjectsAtIndexes:stale];
        if (paths.count == 0) [families removeObjectForKey:family];
    }
}

BOOL RecordIsCurrentAtRelativePath(NSString* relative,
                                   NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
                                   NSURL* root);

void ClearSharingMetadata(NSMutableDictionary* record, BOOL clearExactGroup) {
    if (record == nil) return;
    [record removeObjectForKey:@"sharingMode"];
    [record removeObjectForKey:@"sharedBytes"];
    [record removeObjectForKey:@"source"];
    if (clearExactGroup) [record removeObjectForKey:@"exactGroup"];
}

void ReconcileCatalogRelationships(
    NSURL* root,
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* anchors,
    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families,
    NSMutableDictionary<NSString*, NSMutableDictionary*>* records) {
    // First discard records whose inode/size/timestamps no longer identify the
    // file they were computed from. This also removes stale lookup anchors.
    PruneCatalog(root, anchors, families, records);

    NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* exactGroups =
        [NSMutableDictionary dictionary];
    for (NSString* relative in records) {
        NSString* group = [records[relative][@"exactGroup"] isKindOfClass:NSString.class]
            ? records[relative][@"exactGroup"] : nil;
        if (group.length == 0) continue;
        NSMutableArray<NSString*>* members = exactGroups[group];
        if (members == nil) {
            members = [NSMutableArray array];
            exactGroups[group] = members;
        }
        [members addObject:relative];
    }

    for (NSString* group in exactGroups) {
        NSArray<NSString*>* members = exactGroups[group];
        if (members.count >= 2) continue;
        // A singleton clone lineage no longer saves physical storage. Make it
        // eligible for a future exact/delta relationship instead of pinning a
        // stale "already compacted" role forever.
        NSMutableDictionary* record = members.count == 1 ? records[members.firstObject] : nil;
        NSString* mode = [record[@"sharingMode"] isKindOfClass:NSString.class]
            ? record[@"sharingMode"] : nil;
        if ([mode isEqualToString:@"exact"]) ClearSharingMetadata(record, YES);
        else [record removeObjectForKey:@"exactGroup"];
    }

    NSMutableSet<NSString*>* liveDeltaSources = [NSMutableSet set];
    for (NSString* relative in records.allKeys.copy) {
        NSMutableDictionary* record = records[relative];
        NSString* mode = [record[@"sharingMode"] isKindOfClass:NSString.class]
            ? record[@"sharingMode"] : nil;
        if (![mode isEqualToString:@"delta"]) continue;
        NSString* source = [record[@"source"] isKindOfClass:NSString.class]
            ? record[@"source"] : nil;
        const BOOL validSource = source.length > 0 && ![source isEqualToString:relative] &&
            RecordIsCurrentAtRelativePath(source, records, root);
        if (!validSource) {
            ClearSharingMetadata(record, NO);
            continue;
        }
        [liveDeltaSources addObject:source];
    }

    for (NSString* relative in records) {
        NSMutableDictionary* record = records[relative];
        if ([liveDeltaSources containsObject:relative]) record[@"deltaAnchor"] = @YES;
        else [record removeObjectForKey:@"deltaAnchor"];
    }
}

NSArray<NSURL*>* InstalledApplicationBundles(NSURL* root) {
    NSArray* keys = @[NSURLIsDirectoryKey, NSURLIsSymbolicLinkKey];
    NSArray<NSURL*>* children = [NSFileManager.defaultManager contentsOfDirectoryAtURL:root
        includingPropertiesForKeys:keys options:NSDirectoryEnumerationSkipsHiddenFiles error:nil];
    NSMutableArray<NSURL*>* bundles = [NSMutableArray array];
    for (NSURL* child in children) {
        NSDictionary* values = [child resourceValuesForKeys:keys error:nil];
        if ([values[NSURLIsDirectoryKey] boolValue] && ![values[NSURLIsSymbolicLinkKey] boolValue] &&
            [child.pathExtension.lowercaseString isEqualToString:@"app"]) [bundles addObject:child];
    }
    [bundles sortUsingComparator:^NSComparisonResult(NSURL* left, NSURL* right) {
        return [left.lastPathComponent localizedStandardCompare:right.lastPathComponent];
    }];
    return bundles;
}

BOOL RecordIsCurrentAtRelativePath(NSString* relative,
                                   NSMutableDictionary<NSString*, NSMutableDictionary*>* records,
                                   NSURL* root) {
    NSURL* url = URLForRelativePath(relative, root);
    NSDictionary* record = relative.length > 0 ? records[relative] : nil;
    if (url == nil || record == nil) return NO;
    struct stat st{};
    return lstat(url.fileSystemRepresentation, &st) == 0 && RecordMatchesStat(record, st);
}

}  // namespace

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
    return [self compactBundleAtURL:bundleURL
                   applicationsRoot:applicationsRoot
                     shouldContinue:nil
                              error:error];
}

- (MOSAICCompactStorageResult*)compactBundleAtURL:(NSURL*)bundleURL
                                applicationsRoot:(NSURL*)applicationsRoot
                                  shouldContinue:(BOOL (^ _Nullable)(void))shouldContinue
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
        NSDate* lastMaintenance = nil;
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families = nil;
        NSMutableDictionary<NSString*, NSMutableDictionary*>* records = nil;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped, &families,
                                                    &records, &lastMaintenance);
        if (families == nil) families = [NSMutableDictionary dictionary];
        if (records == nil) records = [NSMutableDictionary dictionary];
        if (!bootstrapped) BootstrapExistingApplications(applicationsRoot, anchors, families, records);
        ReconcileCatalogRelationships(applicationsRoot, anchors, families, records);
        NSMutableDictionary<NSNumber*, NSMutableArray<NSString*>*>* sizes = BuildSizeIndex(records);
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* samples = BuildSampleIndex(records);
        NSMutableSet<NSNumber*>* materializedSizes = [NSMutableSet set];
        NSMutableDictionary<NSString*, NSString*>* verified = [NSMutableDictionary dictionary];
        BOOL cancelled = NO;
        CompactBundleWithCatalog(bundleURL, applicationsRoot, anchors, families, records, sizes,
                                 samples, materializedSizes, verified, result,
                                 shouldContinue, &cancelled);

        NSError* indexError = nil;
        if (!SaveAnchors(anchors, families, records, lastMaintenance, applicationsRoot, &indexError)) {
            operationError = StorageError(MOSAICCompactStorageErrorIndexWrite,
                [NSString stringWithFormat:@"The compact-storage index could not be saved: %@",
                                           indexError.localizedDescription ?: @"unknown error"]);
        } else if (cancelled) {
            operationError = StorageError(MOSAICCompactStorageErrorCancelled,
                @"Compact-storage optimization was interrupted before completion.");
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
        NSDate* lastMaintenance = nil;
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families = nil;
        NSMutableDictionary<NSString*, NSMutableDictionary*>* records = nil;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped, &families,
                                                    &records, &lastMaintenance);
        if (families == nil) families = [NSMutableDictionary dictionary];
        if (records == nil) records = [NSMutableDictionary dictionary];
        if (!bootstrapped) BootstrapExistingApplications(applicationsRoot, anchors, families, records);
        ReconcileCatalogRelationships(applicationsRoot, anchors, families, records);
        RegisterBundle(bundleURL, applicationsRoot, anchors, families, records);
        NSError* indexError = nil;
        saved = SaveAnchors(anchors, families, records, lastMaintenance, applicationsRoot, &indexError);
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
        NSDate* lastMaintenance = nil;
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families = nil;
        NSMutableDictionary<NSString*, NSMutableDictionary*>* records = nil;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped, &families,
                                                    &records, &lastMaintenance);
        if (families == nil) families = [NSMutableDictionary dictionary];
        if (records == nil) records = [NSMutableDictionary dictionary];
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
        NSArray<NSString*>* recordPaths = records.allKeys.copy;
        for (NSString* path in recordPaths) {
            if ([path isEqualToString:bundleRelative] || [path hasPrefix:prefix])
                [records removeObjectForKey:path];
        }
        ReconcileCatalogRelationships(applicationsRoot, anchors, families, records);
        NSError* ignored = nil;
        SaveAnchors(anchors, families, records, lastMaintenance, applicationsRoot, &ignored);
    });
}


- (MOSAICCompactStorageResult*)compactApplicationsRoot:(NSURL*)applicationsRoot
                                                 error:(NSError**)error {
    MOSAICCompactStorageResult* result = [[MOSAICCompactStorageResult alloc] init];
    BOOL isDirectory = NO;
    if (applicationsRoot == nil || ResolvedPath(applicationsRoot).length == 0 ||
        ![NSFileManager.defaultManager fileExistsAtPath:applicationsRoot.path isDirectory:&isDirectory] ||
        !isDirectory) {
        if (error != nullptr) *error = StorageError(MOSAICCompactStorageErrorInvalidRoot,
            @"Compact-storage maintenance requires a valid Applications directory.");
        return result;
    }

    __block NSError* operationError = nil;
    dispatch_sync(_queue, ^{
        BOOL bootstrapped = NO;
        NSDate* previousMaintenance = nil;
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families = nil;
        NSMutableDictionary<NSString*, NSMutableDictionary*>* records = nil;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped, &families,
                                                    &records, &previousMaintenance);
        if (families == nil) families = [NSMutableDictionary dictionary];
        if (records == nil) records = [NSMutableDictionary dictionary];
        // Global maintenance can build v4 metadata while walking the library
        // once. Later bundles can always clone from earlier ones, so a separate
        // bootstrap traversal would only double inode work without increasing
        // dedup coverage. Existing v2/v3 records are still reused opportunistically.
        (void)bootstrapped;
        ReconcileCatalogRelationships(applicationsRoot, anchors, families, records);

        NSMutableDictionary<NSNumber*, NSMutableArray<NSString*>*>* sizes = BuildSizeIndex(records);
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* samples = BuildSampleIndex(records);
        NSMutableSet<NSNumber*>* materializedSizes = [NSMutableSet set];
        NSMutableDictionary<NSString*, NSString*>* verified = [NSMutableDictionary dictionary];
        for (NSURL* bundle in InstalledApplicationBundles(applicationsRoot)) {
            CompactBundleWithCatalog(bundle, applicationsRoot, anchors, families, records, sizes,
                                     samples, materializedSizes, verified, result, nil, nullptr);
        }

        ReconcileCatalogRelationships(applicationsRoot, anchors, families, records);
        NSError* indexError = nil;
        if (!SaveAnchors(anchors, families, records, [NSDate date], applicationsRoot, &indexError)) {
            operationError = StorageError(MOSAICCompactStorageErrorIndexWrite,
                [NSString stringWithFormat:@"Compact-storage maintenance could not save its catalog: %@",
                                           indexError.localizedDescription ?: @"unknown error"]);
        }
    });
    if (error != nullptr) *error = operationError;
    return result;
}

- (MOSAICCompactStorageStatistics*)statisticsForApplicationsRoot:(NSURL*)applicationsRoot
                                                           error:(NSError**)error {
    MOSAICCompactStorageStatistics* statistics = [[MOSAICCompactStorageStatistics alloc] init];
    BOOL isDirectory = NO;
    if (applicationsRoot == nil || ResolvedPath(applicationsRoot).length == 0 ||
        ![NSFileManager.defaultManager fileExistsAtPath:applicationsRoot.path isDirectory:&isDirectory] ||
        !isDirectory) {
        if (error != nullptr) *error = StorageError(MOSAICCompactStorageErrorInvalidRoot,
            @"Compact-storage statistics require a valid Applications directory.");
        return statistics;
    }

    dispatch_sync(_queue, ^{
        BOOL bootstrapped = NO;
        NSDate* lastMaintenance = nil;
        NSMutableDictionary<NSString*, NSMutableArray<NSString*>*>* families = nil;
        NSMutableDictionary<NSString*, NSMutableDictionary*>* records = nil;
        NSMutableDictionary* anchors = LoadAnchors(applicationsRoot, &bootstrapped, &families,
                                                    &records, &lastMaintenance);
        (void)anchors;
        (void)bootstrapped;
        (void)families;
        statistics.lastMaintenanceAt = lastMaintenance;
        if (records == nil) return;

        NSMutableDictionary<NSString*, NSMutableArray<NSDictionary*>*>* exactGroups =
            [NSMutableDictionary dictionary];
        for (NSString* relative in records) {
            NSDictionary* record = records[relative];
            NSURL* file = URLForRelativePath(relative, applicationsRoot);
            struct stat st{};
            if (file == nil || lstat(file.fileSystemRepresentation, &st) != 0 ||
                !RecordMatchesStat(record, st)) continue;
            statistics.indexedFiles += 1;
            statistics.logicalBytes += [record[@"size"] unsignedLongLongValue];

            NSString* exactGroup = [record[@"exactGroup"] isKindOfClass:NSString.class]
                ? record[@"exactGroup"] : nil;
            if (exactGroup.length > 0) {
                NSMutableArray* members = exactGroups[exactGroup];
                if (members == nil) {
                    members = [NSMutableArray array];
                    exactGroups[exactGroup] = members;
                }
                [members addObject:record];
            }

            NSString* mode = [record[@"sharingMode"] isKindOfClass:NSString.class]
                ? record[@"sharingMode"] : nil;
            if (![mode isEqualToString:@"delta"]) continue;
            const uint64_t shared = [record[@"sharedBytes"] unsignedLongLongValue];
            NSString* source = [record[@"source"] isKindOfClass:NSString.class] ? record[@"source"] : nil;
            if (shared == 0 || source.length == 0 ||
                !RecordIsCurrentAtRelativePath(source, records, applicationsRoot)) continue;
            statistics.deltaSharedFiles += 1;
            statistics.deltaSavedBytes += shared;
        }

        for (NSString* group in exactGroups) {
            NSArray<NSDictionary*>* members = exactGroups[group];
            if (members.count < 2) continue;
            NSString* digest = [members.firstObject[@"digest"] isKindOfClass:NSString.class]
                ? members.firstObject[@"digest"] : nil;
            const uint64_t size = [members.firstObject[@"size"] unsignedLongLongValue];
            if (digest.length != 64 || size == 0) continue;
            NSUInteger compatibleMembers = 0;
            for (NSDictionary* member in members) {
                if ([member[@"digest"] isEqualToString:digest] &&
                    [member[@"size"] unsignedLongLongValue] == size) compatibleMembers += 1;
            }
            if (compatibleMembers < 2) continue;
            statistics.exactSharedFiles += compatibleMembers - 1;
            statistics.exactSavedBytes += size * (compatibleMembers - 1);
        }
        statistics.estimatedSavedBytes = statistics.exactSavedBytes + statistics.deltaSavedBytes;
    });
    return statistics;
}

@end
