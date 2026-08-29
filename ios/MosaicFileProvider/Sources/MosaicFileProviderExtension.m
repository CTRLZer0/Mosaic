/*
 * Mosaic — Files.app VFS bridge.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: nonreplicated File Provider exposing only the curated Mosaic VFS.
 * Changelog:
 * - 2026-08-29: initial stable-ID local File Provider implementation.
 */
#import <FileProvider/FileProvider.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <sys/stat.h>

#import "../../../src/platform/ios/MosaicSharedVFSStorage.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicProviderIndexName = @".fileprovider-index.plist";
static NSString* const kMosaicMountApplications = @"Applications";
static NSString* const kMosaicMountFiles = @"Files";
static NSString* const kMosaicMountAppData = @"AppData";
static NSString* const kMosaicMountShared = @"Shared";
static NSFileProviderItemIdentifier const kMosaicMountApplicationsID = @"mount.applications";
static NSFileProviderItemIdentifier const kMosaicMountFilesID = @"mount.files";
static NSFileProviderItemIdentifier const kMosaicMountAppDataID = @"mount.appdata";
static NSFileProviderItemIdentifier const kMosaicMountSharedID = @"mount.shared";

static NSError* MosaicProviderError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.fileprovider" code:code
                           userInfo:@{NSLocalizedDescriptionKey: message ?: @"File Provider error"}];
}

static NSError* MosaicNoSuchItem(NSFileProviderItemIdentifier identifier) {
    return [NSError fileProviderErrorForNonExistentItemWithIdentifier:identifier];
}

static BOOL MosaicSafeFilename(NSString* name) {
    NSString* value = [name stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    return value.length > 0 && ![value isEqualToString:@"."] && ![value isEqualToString:@".."] &&
        ![value containsString:@"/"] && ![value containsString:@":"] &&
        [value rangeOfCharacterFromSet:NSCharacterSet.controlCharacterSet].location == NSNotFound;
}

static NSString* _Nullable MosaicFilesystemIdentity(NSURL* url) {
    if (url == nil) return nil;
    struct stat st = {};
    if (lstat(url.fileSystemRepresentation, &st) != 0) return nil;
    return [NSString stringWithFormat:@"%llu:%llu:%lld:%ld",
        (unsigned long long)st.st_dev,
        (unsigned long long)st.st_ino,
        (long long)st.st_birthtimespec.tv_sec,
        (long)st.st_birthtimespec.tv_nsec];
}

static NSFileProviderItemIdentifier _Nullable MosaicFixedIdentifierForRelative(NSString* relative) {
    if ([relative isEqualToString:kMosaicMountApplications]) return kMosaicMountApplicationsID;
    if ([relative isEqualToString:kMosaicMountFiles]) return kMosaicMountFilesID;
    if ([relative isEqualToString:kMosaicMountAppData]) return kMosaicMountAppDataID;
    if ([relative isEqualToString:kMosaicMountShared]) return kMosaicMountSharedID;
    return nil;
}

static NSString* _Nullable MosaicRelativeForFixedIdentifier(NSFileProviderItemIdentifier identifier) {
    if ([identifier isEqualToString:kMosaicMountApplicationsID]) return kMosaicMountApplications;
    if ([identifier isEqualToString:kMosaicMountFilesID]) return kMosaicMountFiles;
    if ([identifier isEqualToString:kMosaicMountAppDataID]) return kMosaicMountAppData;
    if ([identifier isEqualToString:kMosaicMountSharedID]) return kMosaicMountShared;
    return nil;
}

static BOOL MosaicRelativeIsApplications(NSString* relative) {
    return [relative isEqualToString:kMosaicMountApplications] ||
        [relative hasPrefix:[kMosaicMountApplications stringByAppendingString:@"/"]];
}

static BOOL MosaicRelativeIsMountRoot(NSString* relative) {
    return MosaicFixedIdentifierForRelative(relative) != nil;
}

@interface MosaicFileProviderItem : NSObject <NSFileProviderItem>
@property(nonatomic, copy) NSFileProviderItemIdentifier itemIdentifier;
@property(nonatomic, copy) NSFileProviderItemIdentifier parentItemIdentifier;
@property(nonatomic, copy) NSString* filename;
@property(nonatomic, strong) UTType* contentType;
@property(nonatomic, assign) NSFileProviderItemCapabilities capabilities;
@property(nonatomic, copy, nullable) NSNumber* documentSize;
@property(nonatomic, copy, nullable) NSNumber* childItemCount;
@property(nonatomic, copy, nullable) NSDate* contentModificationDate;
@property(nonatomic, copy, nullable) NSDate* creationDate;
@end

@implementation MosaicFileProviderItem
- (NSString*)typeIdentifier { return self.contentType.identifier; }
@end

@class MosaicFileProviderExtension;

@interface MosaicFileProviderEnumerator : NSObject <NSFileProviderEnumerator>
- (instancetype)initWithProvider:(MosaicFileProviderExtension*)provider
              containerIdentifier:(NSFileProviderItemIdentifier)identifier;
@end

@interface MosaicFileProviderExtension : NSFileProviderExtension
- (nullable NSArray<id<NSFileProviderItem>>*)itemsForContainerIdentifier:
    (NSFileProviderItemIdentifier)identifier error:(NSError**)error;
@end

@interface MosaicFileProviderEnumerator ()
@property(nonatomic, weak) MosaicFileProviderExtension* provider;
@property(nonatomic, copy) NSFileProviderItemIdentifier containerIdentifier;
@property(nonatomic, assign) BOOL invalidated;
@end

@implementation MosaicFileProviderEnumerator

- (instancetype)initWithProvider:(MosaicFileProviderExtension*)provider
              containerIdentifier:(NSFileProviderItemIdentifier)identifier {
    self = [super init];
    if (self) {
        _provider = provider;
        _containerIdentifier = [identifier copy];
    }
    return self;
}

- (void)invalidate { self.invalidated = YES; }

- (void)enumerateItemsForObserver:(id<NSFileProviderEnumerationObserver>)observer
                   startingAtPage:(NSFileProviderPage)page {
    (void)page;
    if (self.invalidated || self.provider == nil) {
        [observer finishEnumeratingWithError:MosaicProviderError(20, @"Enumerator invalidato.")];
        return;
    }
    NSError* error = nil;
    NSArray<id<NSFileProviderItem>>* items =
        [self.provider itemsForContainerIdentifier:self.containerIdentifier error:&error];
    if (items == nil) {
        [observer finishEnumeratingWithError:error ?: MosaicProviderError(21, @"Enumerazione non riuscita.")];
        return;
    }
    [observer didEnumerateItems:items];
    [observer finishEnumeratingUpToPage:nil];
}

@end

@interface MosaicFileProviderExtension ()
@property(nonatomic, strong) NSFileManager* fileManager;
@end

@implementation MosaicFileProviderExtension

- (instancetype)init {
    self = [super init];
    if (self) {
        _fileManager = [[NSFileManager alloc] init];
        NSError* layoutError = nil;
        if (!MOSAICEnsureSharedVFSLayout(&layoutError)) {
            NSLog(@"[MosaicFileProvider] VFS layout unavailable: %@", layoutError.localizedDescription);
        }
        [self.fileManager createDirectoryAtURL:self.documentStorageURL
                   withIntermediateDirectories:YES attributes:nil error:nil];
    }
    return self;
}

#pragma mark - Root / containment

- (nullable NSURL*)backendRootURL {
    return MOSAICSharedVFSRootURL();
}

- (NSURL*)resolvedURL:(NSURL*)url {
    return url.URLByResolvingSymlinksInPath.URLByStandardizingPath;
}

- (BOOL)url:(NSURL*)url isContainedByRoot:(NSURL*)root {
    if (url == nil || root == nil) return NO;
    NSString* rootPath = [self resolvedURL:root].path;
    NSString* candidate = [self resolvedURL:url].path;
    if (rootPath.length == 0 || candidate.length == 0) return NO;
    if ([candidate isEqualToString:rootPath]) return YES;
    return [candidate hasPrefix:[rootPath stringByAppendingString:@"/"]];
}

- (nullable NSString*)relativePathForBackendURL:(NSURL*)url {
    NSURL* root = self.backendRootURL;
    if (root == nil || ![self url:url isContainedByRoot:root]) return nil;
    NSString* rootPath = [self resolvedURL:root].path;
    NSString* candidate = [self resolvedURL:url].path;
    if ([candidate isEqualToString:rootPath]) return @"";
    return [candidate substringFromIndex:rootPath.length + 1];
}

- (nullable NSURL*)backendURLForRelativePath:(NSString*)relative mustExist:(BOOL)mustExist {
    NSURL* root = self.backendRootURL;
    if (root == nil) return nil;
    if (relative.length == 0) return root;
    NSArray<NSString*>* components = [relative pathComponents];
    for (NSString* component in components) {
        if ([component isEqualToString:@".."] || [component isEqualToString:@"."] ||
            [component isEqualToString:@"/"] || component.length == 0) return nil;
    }
    NSURL* candidate = [root URLByAppendingPathComponent:relative];
    NSURL* resolved = [self resolvedURL:candidate];
    if (![self url:resolved isContainedByRoot:root]) return nil;
    if (mustExist && ![self.fileManager fileExistsAtPath:resolved.path]) return nil;
    return resolved;
}

- (BOOL)backendURLIsSymbolicLink:(NSURL*)url {
    NSNumber* value = nil;
    [url getResourceValue:&value forKey:NSURLIsSymbolicLinkKey error:nil];
    return value.boolValue;
}

- (nullable NSString*)relativePathForStorageURL:(NSURL*)url {
    NSURL* root = self.documentStorageURL.URLByStandardizingPath;
    NSURL* candidate = url.URLByStandardizingPath;
    NSString* rootPath = root.path;
    NSString* path = candidate.path;
    if ([path isEqualToString:rootPath]) return @"";
    NSString* prefix = [rootPath stringByAppendingString:@"/"];
    if (![path hasPrefix:prefix]) return nil;
    NSString* relative = [path substringFromIndex:prefix.length];
    if ([relative pathComponents].count == 0 || [relative containsString:@"../"]) return nil;
    return relative;
}

#pragma mark - Stable persistent index

- (NSURL*)indexURL {
    return [self.backendRootURL URLByAppendingPathComponent:kMosaicProviderIndexName];
}

- (NSMutableDictionary<NSString*, NSMutableDictionary*>*)loadIndexLocked {
    NSDictionary* stored = [NSDictionary dictionaryWithContentsOfURL:self.indexURL];
    NSMutableDictionary* records = [NSMutableDictionary dictionary];
    NSDictionary* source = [stored[@"records"] isKindOfClass:NSDictionary.class] ? stored[@"records"] : @{};
    [source enumerateKeysAndObjectsUsingBlock:^(NSString* key, NSDictionary* value, BOOL* stop) {
        (void)stop;
        if ([key isKindOfClass:NSString.class] && [value isKindOfClass:NSDictionary.class]) {
            records[key] = [value mutableCopy];
        }
    }];
    return records;
}

- (void)saveIndexLocked:(NSDictionary*)records {
    if (self.backendRootURL == nil) return;
    NSDictionary* payload = @{ @"version": @1, @"records": records ?: @{} };
    [payload writeToURL:self.indexURL atomically:YES];
}

- (void)updateIndexIdentifier:(NSString*)identifier relative:(NSString*)relative identity:(NSString*)identity {
    if (identifier.length == 0 || relative.length == 0 || identity.length == 0) return;
    @synchronized (self) {
        NSMutableDictionary* records = [self loadIndexLocked];
        records[identifier] = [@{ @"relative": relative, @"identity": identity } mutableCopy];
        [self saveIndexLocked:records];
    }
}

- (void)removeIndexRecordsUnderRelative:(NSString*)relative {
    if (relative.length == 0) return;
    @synchronized (self) {
        NSMutableDictionary* records = [self loadIndexLocked];
        NSString* prefix = [relative stringByAppendingString:@"/"];
        NSArray* keys = records.allKeys.copy;
        for (NSString* key in keys) {
            NSString* stored = records[key][@"relative"];
            if ([stored isEqualToString:relative] || [stored hasPrefix:prefix]) [records removeObjectForKey:key];
        }
        [self saveIndexLocked:records];
    }
}

- (nullable NSURL*)scanForFilesystemIdentity:(NSString*)identity {
    NSURL* root = self.backendRootURL;
    if (root == nil || identity.length == 0) return nil;
    NSArray* keys = @[NSURLIsSymbolicLinkKey, NSURLIsDirectoryKey];
    NSDirectoryEnumerator<NSURL*>* enumerator = [self.fileManager enumeratorAtURL:root
        includingPropertiesForKeys:keys
                           options:NSDirectoryEnumerationSkipsHiddenFiles
                      errorHandler:^BOOL(NSURL* url, NSError* error) {
        (void)url; (void)error; return YES;
    }];
    NSUInteger budget = 100000;
    for (NSURL* candidate in enumerator) {
        if (budget-- == 0) break;
        if ([self backendURLIsSymbolicLink:candidate]) {
            [enumerator skipDescendants];
            continue;
        }
        if ([MosaicFilesystemIdentity(candidate) isEqualToString:identity]) return candidate;
    }
    return nil;
}

- (nullable NSFileProviderItemIdentifier)identifierForBackendURL:(NSURL*)url {
    NSString* relative = [self relativePathForBackendURL:url];
    if (relative == nil) return nil;
    if (relative.length == 0) return NSFileProviderRootContainerItemIdentifier;
    NSFileProviderItemIdentifier fixed = MosaicFixedIdentifierForRelative(relative);
    if (fixed != nil) return fixed;
    if ([self backendURLIsSymbolicLink:url]) return nil;

    NSString* identity = MosaicFilesystemIdentity(url);
    if (identity.length == 0) return nil;
    @synchronized (self) {
        NSMutableDictionary* records = [self loadIndexLocked];
        __block NSString* matched = nil;
        [records enumerateKeysAndObjectsUsingBlock:^(NSString* key, NSDictionary* record, BOOL* stop) {
            if ([record[@"identity"] isEqualToString:identity]) {
                matched = key;
                *stop = YES;
            }
        }];
        if (matched == nil) matched = [@"id." stringByAppendingString:NSUUID.UUID.UUIDString.lowercaseString];
        records[matched] = [@{ @"relative": relative, @"identity": identity } mutableCopy];
        [self saveIndexLocked:records];
        return matched;
    }
}

- (nullable NSString*)relativePathForIdentifier:(NSFileProviderItemIdentifier)identifier {
    if ([identifier isEqualToString:NSFileProviderRootContainerItemIdentifier]) return @"";
    NSString* fixed = MosaicRelativeForFixedIdentifier(identifier);
    if (fixed != nil) return fixed;
    if (![identifier hasPrefix:@"id."]) return nil;

    @synchronized (self) {
        NSMutableDictionary* records = [self loadIndexLocked];
        NSMutableDictionary* record = records[identifier];
        NSString* relative = record[@"relative"];
        NSString* identity = record[@"identity"];
        NSURL* candidate = relative.length > 0 ? [self backendURLForRelativePath:relative mustExist:YES] : nil;
        if (candidate != nil && [MosaicFilesystemIdentity(candidate) isEqualToString:identity]) return relative;

        NSURL* relocated = [self scanForFilesystemIdentity:identity];
        NSString* relocatedRelative = [self relativePathForBackendURL:relocated];
        if (relocatedRelative.length > 0) {
            record[@"relative"] = relocatedRelative;
            [self saveIndexLocked:records];
            return relocatedRelative;
        }
        return nil;
    }
}

- (nullable NSURL*)backendURLForIdentifier:(NSFileProviderItemIdentifier)identifier {
    NSString* relative = [self relativePathForIdentifier:identifier];
    if (relative == nil) return nil;
    return [self backendURLForRelativePath:relative mustExist:YES];
}

#pragma mark - Item metadata

- (UTType*)contentTypeForURL:(NSURL*)url directory:(BOOL)isDirectory package:(BOOL)isPackage {
    if (isPackage) return UTTypePackage;
    if (isDirectory) return UTTypeFolder;
    NSString* extension = url.pathExtension;
    UTType* inferred = extension.length > 0 ? [UTType typeWithFilenameExtension:extension] : nil;
    return inferred ?: UTTypeData;
}

- (NSUInteger)visibleChildCountAtURL:(NSURL*)url {
    NSArray<NSURL*>* children = [self.fileManager contentsOfDirectoryAtURL:url
        includingPropertiesForKeys:@[NSURLIsSymbolicLinkKey]
                           options:NSDirectoryEnumerationSkipsHiddenFiles error:nil];
    NSUInteger count = 0;
    for (NSURL* child in children) {
        if (![self backendURLIsSymbolicLink:child]) ++count;
    }
    return count;
}

- (nullable MosaicFileProviderItem*)itemForBackendURL:(NSURL*)url error:(NSError**)error {
    NSString* relative = [self relativePathForBackendURL:url];
    if (relative == nil) {
        if (error != NULL) *error = MosaicProviderError(30, @"Elemento fuori dal VFS Mosaic.");
        return nil;
    }
    NSFileProviderItemIdentifier identifier = [self identifierForBackendURL:url];
    if (identifier == nil) {
        if (error != NULL) *error = MosaicProviderError(31, @"Impossibile assegnare un identificatore stabile.");
        return nil;
    }

    MosaicFileProviderItem* item = [[MosaicFileProviderItem alloc] init];
    item.itemIdentifier = identifier;
    if (relative.length == 0) {
        item.parentItemIdentifier = NSFileProviderRootContainerItemIdentifier;
        item.filename = @"Mosaic";
        item.contentType = UTTypeFolder;
        item.childItemCount = @4;
        item.capabilities = NSFileProviderItemCapabilitiesAllowsReading |
            NSFileProviderItemCapabilitiesAllowsContentEnumerating;
        return item;
    }

    NSString* parentRelative = relative.stringByDeletingLastPathComponent;
    if ([parentRelative isEqualToString:@"."] || parentRelative.length == 0) {
        item.parentItemIdentifier = NSFileProviderRootContainerItemIdentifier;
    } else {
        NSURL* parentURL = [self backendURLForRelativePath:parentRelative mustExist:YES];
        item.parentItemIdentifier = [self identifierForBackendURL:parentURL] ?: NSFileProviderRootContainerItemIdentifier;
    }
    item.filename = url.lastPathComponent ?: relative.lastPathComponent;

    NSDictionary* values = [url resourceValuesForKeys:@[
        NSURLIsDirectoryKey, NSURLIsPackageKey, NSURLFileSizeKey,
        NSURLCreationDateKey, NSURLContentModificationDateKey
    ] error:nil];
    BOOL isDirectory = [values[NSURLIsDirectoryKey] boolValue];
    BOOL isPackage = [values[NSURLIsPackageKey] boolValue] ||
        [url.pathExtension.lowercaseString isEqualToString:@"app"];
    item.contentType = [self contentTypeForURL:url directory:isDirectory package:isPackage];
    item.creationDate = values[NSURLCreationDateKey];
    item.contentModificationDate = values[NSURLContentModificationDateKey];
    if (!isDirectory) item.documentSize = values[NSURLFileSizeKey];
    if (isDirectory && !isPackage) item.childItemCount = @([self visibleChildCountAtURL:url]);

    BOOL readOnly = MosaicRelativeIsApplications(relative);
    BOOL mountRoot = MosaicRelativeIsMountRoot(relative);
    NSFileProviderItemCapabilities capabilities = NSFileProviderItemCapabilitiesAllowsReading;
    if (isDirectory && !isPackage) capabilities |= NSFileProviderItemCapabilitiesAllowsContentEnumerating;
    if (!readOnly) {
        capabilities |= NSFileProviderItemCapabilitiesAllowsWriting;
        if (isDirectory && !isPackage) capabilities |= NSFileProviderItemCapabilitiesAllowsAddingSubItems;
        if (!mountRoot) {
            capabilities |= NSFileProviderItemCapabilitiesAllowsDeleting |
                NSFileProviderItemCapabilitiesAllowsRenaming |
                NSFileProviderItemCapabilitiesAllowsReparenting;
        }
    }
    item.capabilities = capabilities;
    return item;
}

- (nullable id<NSFileProviderItem>)itemForIdentifier:(NSFileProviderItemIdentifier)identifier
                                                error:(NSError**)error {
    NSURL* url = [self backendURLForIdentifier:identifier];
    if (url == nil) {
        if (error != NULL) *error = MosaicNoSuchItem(identifier);
        return nil;
    }
    return [self itemForBackendURL:url error:error];
}

#pragma mark - Persistent ID / storage URL inverse

- (nullable NSFileProviderItemIdentifier)persistentIdentifierForItemAtURL:(NSURL*)url {
    NSString* relative = [self relativePathForStorageURL:url];
    if (relative == nil) return nil;
    if (relative.length == 0) return NSFileProviderRootContainerItemIdentifier;
    NSURL* backend = [self backendURLForRelativePath:relative mustExist:YES];
    return backend != nil ? [self identifierForBackendURL:backend] : nil;
}

- (nullable NSURL*)URLForItemWithPersistentIdentifier:(NSFileProviderItemIdentifier)identifier {
    NSString* relative = [self relativePathForIdentifier:identifier];
    if (relative == nil) return nil;
    NSURL* url = relative.length > 0
        ? [self.documentStorageURL URLByAppendingPathComponent:relative]
        : self.documentStorageURL;
    return [self relativePathForStorageURL:url] != nil ? url : nil;
}

#pragma mark - Enumeration

- (nullable NSArray<id<NSFileProviderItem>>*)itemsForContainerIdentifier:
    (NSFileProviderItemIdentifier)identifier error:(NSError**)error {
    if ([identifier isEqualToString:NSFileProviderWorkingSetContainerItemIdentifier]) {
        identifier = NSFileProviderRootContainerItemIdentifier;
    }
    NSURL* container = [self backendURLForIdentifier:identifier];
    if (container == nil) {
        if (error != NULL) *error = MosaicNoSuchItem(identifier);
        return nil;
    }

    NSNumber* isDirectory = nil;
    NSNumber* isPackage = nil;
    [container getResourceValue:&isDirectory forKey:NSURLIsDirectoryKey error:nil];
    [container getResourceValue:&isPackage forKey:NSURLIsPackageKey error:nil];
    if (!isDirectory.boolValue || isPackage.boolValue ||
        [container.pathExtension.lowercaseString isEqualToString:@"app"]) {
        id<NSFileProviderItem> item = [self itemForBackendURL:container error:error];
        return item != nil ? @[item] : nil;
    }

    NSArray<NSURL*>* children = [self.fileManager contentsOfDirectoryAtURL:container
        includingPropertiesForKeys:@[NSURLIsSymbolicLinkKey, NSURLIsDirectoryKey, NSURLIsPackageKey]
                           options:NSDirectoryEnumerationSkipsHiddenFiles error:error];
    if (children == nil) return nil;
    NSMutableArray<id<NSFileProviderItem>>* items = [NSMutableArray arrayWithCapacity:children.count];
    for (NSURL* child in children) {
        if ([self backendURLIsSymbolicLink:child]) continue;
        if (![self url:child isContainedByRoot:self.backendRootURL]) continue;
        id<NSFileProviderItem> item = [self itemForBackendURL:child error:nil];
        if (item != nil) [items addObject:item];
    }
    [items sortUsingComparator:^NSComparisonResult(id<NSFileProviderItem> left,
                                                    id<NSFileProviderItem> right) {
        return [left.filename localizedStandardCompare:right.filename];
    }];
    return items;
}

- (nullable id<NSFileProviderEnumerator>)enumeratorForContainerItemIdentifier:
    (NSFileProviderItemIdentifier)containerItemIdentifier error:(NSError**)error {
    if ([containerItemIdentifier isEqualToString:NSFileProviderTrashContainerItemIdentifier]) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:NSCocoaErrorDomain code:NSFeatureUnsupportedError userInfo:nil];
        }
        return nil;
    }
    if (![containerItemIdentifier isEqualToString:NSFileProviderWorkingSetContainerItemIdentifier] &&
        [self backendURLForIdentifier:containerItemIdentifier] == nil) {
        if (error != NULL) *error = MosaicNoSuchItem(containerItemIdentifier);
        return nil;
    }
    return [[MosaicFileProviderEnumerator alloc] initWithProvider:self
                                              containerIdentifier:containerItemIdentifier];
}

#pragma mark - Placeholder / materialization

- (NSDictionary<NSURLResourceKey, id>*)placeholderMetadataForItem:(id<NSFileProviderItem>)item {
    NSMutableDictionary* metadata = [NSMutableDictionary dictionary];
    metadata[NSURLNameKey] = item.filename;
    if (item.documentSize != nil) metadata[NSURLFileSizeKey] = item.documentSize;
    if (item.contentModificationDate != nil) metadata[NSURLContentModificationDateKey] = item.contentModificationDate;
    if ([item.contentType conformsToType:UTTypeFolder]) metadata[NSURLFileResourceTypeKey] = NSURLFileResourceTypeDirectory;
    else metadata[NSURLFileResourceTypeKey] = NSURLFileResourceTypeRegular;
    return metadata;
}

- (void)providePlaceholderAtURL:(NSURL*)url
              completionHandler:(void (^)(NSError* _Nullable error))completionHandler {
    NSFileProviderItemIdentifier identifier = [self persistentIdentifierForItemAtURL:url];
    if (identifier == nil) {
        completionHandler(MosaicProviderError(40, @"URL placeholder fuori dallo storage provider."));
        return;
    }
    NSError* itemError = nil;
    id<NSFileProviderItem> item = [self itemForIdentifier:identifier error:&itemError];
    if (item == nil) {
        completionHandler(itemError);
        return;
    }
    [self.fileManager createDirectoryAtURL:url.URLByDeletingLastPathComponent
               withIntermediateDirectories:YES attributes:nil error:nil];
    NSError* placeholderError = nil;
    [NSFileProviderManager writePlaceholderAtURL:url
                                     withMetadata:[self placeholderMetadataForItem:item]
                                            error:&placeholderError];
    completionHandler(placeholderError);
}

- (void)startProvidingItemAtURL:(NSURL*)url
              completionHandler:(void (^)(NSError* _Nullable error))completionHandler {
    NSFileProviderItemIdentifier identifier = [self persistentIdentifierForItemAtURL:url];
    if (identifier == nil) {
        completionHandler(MosaicProviderError(41, @"URL richiesto fuori dallo storage provider."));
        return;
    }
    NSURL* backend = [self backendURLForIdentifier:identifier];
    if (backend == nil) {
        completionHandler(MosaicNoSuchItem(identifier));
        return;
    }
    NSError* error = nil;
    [self.fileManager createDirectoryAtURL:url.URLByDeletingLastPathComponent
               withIntermediateDirectories:YES attributes:nil error:&error];
    if (error != nil) { completionHandler(error); return; }
    [self.fileManager removeItemAtURL:url error:nil];
    if (![self.fileManager copyItemAtURL:backend toURL:url error:&error]) {
        completionHandler(error);
        return;
    }
    completionHandler(nil);
}

- (void)stopProvidingItemAtURL:(NSURL*)url {
    [self.fileManager removeItemAtURL:url error:nil];
    [self providePlaceholderAtURL:url completionHandler:^(NSError* error) {
        if (error != nil) NSLog(@"[MosaicFileProvider] placeholder restore failed: %@", error.localizedDescription);
    }];
}

#pragma mark - Mutation helpers

- (BOOL)relativePathIsWritable:(NSString*)relative {
    if (relative.length == 0 || MosaicRelativeIsApplications(relative)) return NO;
    return [relative isEqualToString:kMosaicMountFiles] ||
        [relative hasPrefix:[kMosaicMountFiles stringByAppendingString:@"/"]] ||
        [relative isEqualToString:kMosaicMountAppData] ||
        [relative hasPrefix:[kMosaicMountAppData stringByAppendingString:@"/"]] ||
        [relative isEqualToString:kMosaicMountShared] ||
        [relative hasPrefix:[kMosaicMountShared stringByAppendingString:@"/"]];
}

- (void)signalContainerIdentifier:(NSFileProviderItemIdentifier)identifier {
    if (identifier == nil) return;
    [[NSFileProviderManager defaultManager]
        signalEnumeratorForContainerItemIdentifier:identifier
                                  completionHandler:^(NSError* error) {
        if (error != nil) NSLog(@"[MosaicFileProvider] signal enumerator: %@", error.localizedDescription);
    }];
}

- (nullable NSURL*)validatedWritableParentForIdentifier:(NSFileProviderItemIdentifier)identifier
                                                   error:(NSError**)error {
    NSURL* parent = [self backendURLForIdentifier:identifier];
    NSString* relative = [self relativePathForBackendURL:parent];
    NSNumber* directory = nil;
    [parent getResourceValue:&directory forKey:NSURLIsDirectoryKey error:nil];
    if (parent == nil || !directory.boolValue || ![self relativePathIsWritable:relative]) {
        if (error != NULL) *error = MosaicProviderError(50, @"La destinazione VFS è di sola lettura o non valida.");
        return nil;
    }
    return parent;
}

- (BOOL)replaceBackendItemAtURL:(NSURL*)backend withStorageURL:(NSURL*)storage error:(NSError**)error {
    NSString* relative = [self relativePathForBackendURL:backend];
    if (![self relativePathIsWritable:relative]) {
        if (error != NULL) *error = MosaicProviderError(51, @"Il mount Applications è di sola lettura.");
        return NO;
    }
    NSURL* parent = backend.URLByDeletingLastPathComponent;
    NSURL* temporary = [parent URLByAppendingPathComponent:
        [@".mosaic-provider-" stringByAppendingString:NSUUID.UUID.UUIDString]];
    NSURL* backup = [parent URLByAppendingPathComponent:
        [@".mosaic-provider-backup-" stringByAppendingString:NSUUID.UUID.UUIDString]];
    [self.fileManager removeItemAtURL:temporary error:nil];
    NSError* localError = nil;
    if (![self.fileManager copyItemAtURL:storage toURL:temporary error:&localError]) {
        if (error != NULL) *error = localError;
        return NO;
    }
    BOOL hadOriginal = [self.fileManager fileExistsAtPath:backend.path];
    if (hadOriginal && ![self.fileManager moveItemAtURL:backend toURL:backup error:&localError]) {
        [self.fileManager removeItemAtURL:temporary error:nil];
        if (error != NULL) *error = localError;
        return NO;
    }
    if (![self.fileManager moveItemAtURL:temporary toURL:backend error:&localError]) {
        if (hadOriginal) [self.fileManager moveItemAtURL:backup toURL:backend error:nil];
        [self.fileManager removeItemAtURL:temporary error:nil];
        if (error != NULL) *error = localError;
        return NO;
    }
    if (hadOriginal) [self.fileManager removeItemAtURL:backup error:nil];
    return YES;
}

- (void)itemChangedAtURL:(NSURL*)url {
    NSString* relative = [self relativePathForStorageURL:url];
    NSURL* backend = relative.length > 0 ? [self backendURLForRelativePath:relative mustExist:YES] : nil;
    if (backend == nil || ![self relativePathIsWritable:relative]) return;
    NSError* error = nil;
    if ([self replaceBackendItemAtURL:backend withStorageURL:url error:&error]) {
        NSString* identity = MosaicFilesystemIdentity(backend);
        NSFileProviderItemIdentifier identifier = [self identifierForBackendURL:backend];
        if ([identifier hasPrefix:@"id."]) [self updateIndexIdentifier:identifier relative:relative identity:identity];
        NSString* parentRelative = relative.stringByDeletingLastPathComponent;
        NSURL* parentURL = [self backendURLForRelativePath:parentRelative mustExist:YES];
        [self signalContainerIdentifier:[self identifierForBackendURL:parentURL]];
    } else if (error != nil) {
        NSLog(@"[MosaicFileProvider] itemChanged rejected: %@", error.localizedDescription);
    }
}

#pragma mark - User-driven actions

- (void)createDirectoryWithName:(NSString*)directoryName
          inParentItemIdentifier:(NSFileProviderItemIdentifier)parentItemIdentifier
               completionHandler:(void (^)(id<NSFileProviderItem> _Nullable, NSError* _Nullable))completionHandler {
    if (!MosaicSafeFilename(directoryName)) {
        completionHandler(nil, MosaicProviderError(60, @"Nome cartella non valido."));
        return;
    }
    NSError* error = nil;
    NSURL* parent = [self validatedWritableParentForIdentifier:parentItemIdentifier error:&error];
    if (parent == nil) { completionHandler(nil, error); return; }
    NSURL* destination = [parent URLByAppendingPathComponent:directoryName isDirectory:YES];
    if (![self.fileManager createDirectoryAtURL:destination withIntermediateDirectories:NO
                                      attributes:nil error:&error]) {
        completionHandler(nil, error); return;
    }
    id<NSFileProviderItem> item = [self itemForBackendURL:destination error:&error];
    [self signalContainerIdentifier:parentItemIdentifier];
    completionHandler(item, error);
}

- (void)deleteItemWithIdentifier:(NSFileProviderItemIdentifier)itemIdentifier
               completionHandler:(void (^)(NSError* _Nullable))completionHandler {
    NSURL* source = [self backendURLForIdentifier:itemIdentifier];
    NSString* relative = [self relativePathForBackendURL:source];
    if (source == nil || ![self relativePathIsWritable:relative] || MosaicRelativeIsMountRoot(relative)) {
        completionHandler(MosaicProviderError(61, @"Questo elemento VFS non può essere eliminato."));
        return;
    }
    NSString* parentRelative = relative.stringByDeletingLastPathComponent;
    NSURL* parentURL = [self backendURLForRelativePath:parentRelative mustExist:YES];
    NSError* error = nil;
    if (![self.fileManager removeItemAtURL:source error:&error]) {
        completionHandler(error); return;
    }
    [self removeIndexRecordsUnderRelative:relative];
    [self signalContainerIdentifier:[self identifierForBackendURL:parentURL]];
    completionHandler(nil);
}

- (void)importDocumentAtURL:(NSURL*)fileURL
     toParentItemIdentifier:(NSFileProviderItemIdentifier)parentItemIdentifier
          completionHandler:(void (^)(id<NSFileProviderItem> _Nullable, NSError* _Nullable))completionHandler {
    NSString* name = fileURL.lastPathComponent;
    if (!MosaicSafeFilename(name)) {
        completionHandler(nil, MosaicProviderError(62, @"Nome file non valido.")); return;
    }
    NSError* error = nil;
    NSURL* parent = [self validatedWritableParentForIdentifier:parentItemIdentifier error:&error];
    if (parent == nil) { completionHandler(nil, error); return; }
    NSURL* destination = [parent URLByAppendingPathComponent:name];
    if ([self.fileManager fileExistsAtPath:destination.path]) {
        completionHandler(nil, [NSError errorWithDomain:NSFileProviderErrorDomain
                                                   code:NSFileProviderErrorFilenameCollision
                                               userInfo:nil]);
        return;
    }
    if (![self.fileManager copyItemAtURL:fileURL toURL:destination error:&error]) {
        completionHandler(nil, error); return;
    }
    id<NSFileProviderItem> item = [self itemForBackendURL:destination error:&error];
    [self signalContainerIdentifier:parentItemIdentifier];
    completionHandler(item, error);
}

- (void)renameItemWithIdentifier:(NSFileProviderItemIdentifier)itemIdentifier
                          toName:(NSString*)itemName
               completionHandler:(void (^)(id<NSFileProviderItem> _Nullable, NSError* _Nullable))completionHandler {
    if (!MosaicSafeFilename(itemName)) {
        completionHandler(nil, MosaicProviderError(63, @"Nuovo nome non valido.")); return;
    }
    NSURL* source = [self backendURLForIdentifier:itemIdentifier];
    NSString* oldRelative = [self relativePathForBackendURL:source];
    if (source == nil || ![self relativePathIsWritable:oldRelative] || MosaicRelativeIsMountRoot(oldRelative)) {
        completionHandler(nil, MosaicProviderError(64, @"Questo elemento VFS non può essere rinominato.")); return;
    }
    NSURL* destination = [source.URLByDeletingLastPathComponent URLByAppendingPathComponent:itemName];
    NSError* error = nil;
    if (![self.fileManager moveItemAtURL:source toURL:destination error:&error]) {
        completionHandler(nil, error); return;
    }
    NSString* newRelative = [self relativePathForBackendURL:destination];
    NSString* identity = MosaicFilesystemIdentity(destination);
    if ([itemIdentifier hasPrefix:@"id."]) [self updateIndexIdentifier:itemIdentifier relative:newRelative identity:identity];
    id<NSFileProviderItem> item = [self itemForBackendURL:destination error:&error];
    NSString* parentRelative = newRelative.stringByDeletingLastPathComponent;
    NSURL* parentURL = [self backendURLForRelativePath:parentRelative mustExist:YES];
    [self signalContainerIdentifier:[self identifierForBackendURL:parentURL]];
    completionHandler(item, error);
}

- (void)reparentItemWithIdentifier:(NSFileProviderItemIdentifier)itemIdentifier
      toParentItemWithIdentifier:(NSFileProviderItemIdentifier)parentItemIdentifier
                          newName:(NSString* _Nullable)newName
               completionHandler:(void (^)(id<NSFileProviderItem> _Nullable, NSError* _Nullable))completionHandler {
    NSURL* source = [self backendURLForIdentifier:itemIdentifier];
    NSString* oldRelative = [self relativePathForBackendURL:source];
    if (source == nil || ![self relativePathIsWritable:oldRelative] || MosaicRelativeIsMountRoot(oldRelative)) {
        completionHandler(nil, MosaicProviderError(65, @"Questo elemento VFS non può essere spostato.")); return;
    }
    NSError* error = nil;
    NSURL* parent = [self validatedWritableParentForIdentifier:parentItemIdentifier error:&error];
    if (parent == nil) { completionHandler(nil, error); return; }
    NSString* name = newName.length > 0 ? newName : source.lastPathComponent;
    if (!MosaicSafeFilename(name)) {
        completionHandler(nil, MosaicProviderError(66, @"Nome destinazione non valido.")); return;
    }
    if ([self url:parent isContainedByRoot:source]) {
        completionHandler(nil, MosaicProviderError(67, @"Una cartella non può essere spostata dentro se stessa.")); return;
    }
    NSURL* destination = [parent URLByAppendingPathComponent:name];
    if (![self.fileManager moveItemAtURL:source toURL:destination error:&error]) {
        completionHandler(nil, error); return;
    }
    NSString* newRelative = [self relativePathForBackendURL:destination];
    NSString* identity = MosaicFilesystemIdentity(destination);
    if ([itemIdentifier hasPrefix:@"id."]) [self updateIndexIdentifier:itemIdentifier relative:newRelative identity:identity];
    id<NSFileProviderItem> item = [self itemForBackendURL:destination error:&error];
    NSString* oldParentRelative = oldRelative.stringByDeletingLastPathComponent;
    NSURL* oldParent = [self backendURLForRelativePath:oldParentRelative mustExist:YES];
    [self signalContainerIdentifier:[self identifierForBackendURL:oldParent]];
    [self signalContainerIdentifier:parentItemIdentifier];
    completionHandler(item, error);
}

@end

NS_ASSUME_NONNULL_END
