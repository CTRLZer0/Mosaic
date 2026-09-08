/*
 * Mosaic — mobile virtual filesystem facade.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: curated Finder/Terminal namespace over Mosaic-owned storage only.
 * Changelog:
 * - 2026-09-07: provision a Darwin/Unix guest namespace with a persistent configurable home.
 * - 2026-08-29: back the VFS with the dedicated File Provider app group.
 * - 2026-08-29: resolve symlinks at mount boundaries and protect mount roots.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicVirtualFileSystem.h"

#import "MosaicLibrary.h"
#import "../../../../src/platform/ios/MosaicSharedVFSStorage.h"
#import "MosaicLocalization.h"
#import "MosaicTerminalPreferences.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MosaicVirtualFileSystemDidChangeNotification = @"MosaicVirtualFileSystemDidChangeNotification";

static NSString* const kVFSFilesName = @"Files";
static NSString* const kVFSAppDataName = @"AppData";
static NSString* const kVFSSharedName = @"Shared";

@implementation MosaicVFSNode
@end

@interface MosaicVirtualFileSystem ()
@property(nonatomic, readwrite, strong) NSURL* backingRootURL;
@property(nonatomic, readwrite, strong) NSURL* filesURL;
@property(nonatomic, readwrite, strong) NSURL* applicationsURL;
@property(nonatomic, readwrite, strong) NSURL* appDataURL;
@property(nonatomic, readwrite, strong) NSURL* sharedURL;
@property(nonatomic, readwrite, copy) NSString* guestUsername;
@property(nonatomic, readwrite, strong) NSURL* guestHomeURL;
@end

@implementation MosaicVirtualFileSystem

+ (instancetype)sharedFileSystem {
    static MosaicVirtualFileSystem* fileSystem;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ fileSystem = [[self alloc] initPrivate]; });
    return fileSystem;
}

- (instancetype)init { return MosaicVirtualFileSystem.sharedFileSystem; }

- (instancetype)initPrivate {
    self = [super init];
    if (!self) return nil;
    NSURL* documents = [NSFileManager.defaultManager
        URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;

    NSError* migrationError = nil;
    BOOL sharedReady = MOSAICMigrateLegacyVFSIfNeeded(documents, &migrationError);
    if (sharedReady) {
        _backingRootURL = MOSAICSharedVFSRootURL();
        _applicationsURL = MOSAICSharedVFSApplicationsURL();
        _appDataURL = MOSAICSharedVFSAppDataURL();
        _filesURL = MOSAICSharedVFSFilesURL();
        _sharedURL = MOSAICSharedVFSSharedURL();
    } else {
        // Keep unsigned developer/test builds functional when the VFS app-group
        // entitlement is unavailable. Production packaging requires the group.
        _backingRootURL = documents;
        _applicationsURL = MOSAICLibraryManager.sharedManager.applicationsDirectory;
        _appDataURL = [documents URLByAppendingPathComponent:kVFSAppDataName isDirectory:YES];
        _filesURL = [documents URLByAppendingPathComponent:kVFSFilesName isDirectory:YES];
        _sharedURL = [documents URLByAppendingPathComponent:kVFSSharedName isDirectory:YES];
        if (migrationError != nil) {
            NSLog(@"[MosaicVFS] shared storage unavailable; private fallback: %@",
                  migrationError.localizedDescription);
        }
    }
    for (NSURL* directory in @[ _appDataURL, _filesURL, _sharedURL ]) {
        [NSFileManager.defaultManager createDirectoryAtURL:directory
                               withIntermediateDirectories:YES attributes:nil error:nil];
    }

    // CLI runtimes such as rustls cannot enumerate iPadOS system trust roots.
    // The signed host bundle carries a PEM snapshot exported from the Apple
    // system root keychain at build time. Publish it into /Files so both the
    // terminal command root and graphical guest runners can address it through
    // their normal VFS namespace. Never download or weaken TLS here.
    NSURL* bundledTrust = [NSBundle.mainBundle.bundleURL
        URLByAppendingPathComponent:@"Mosaic/Trust/apple-system-roots.pem" isDirectory:NO];
    NSURL* trustDirectory = [_filesURL URLByAppendingPathComponent:@".mosaic/ssl" isDirectory:YES];
    NSURL* guestTrust = [trustDirectory URLByAppendingPathComponent:@"ca-bundle.pem" isDirectory:NO];
    if ([NSFileManager.defaultManager fileExistsAtPath:bundledTrust.path]) {
        NSError* trustError = nil;
        [NSFileManager.defaultManager createDirectoryAtURL:trustDirectory
                               withIntermediateDirectories:YES attributes:nil error:&trustError];
        NSData* trustData = trustError == nil ? [NSData dataWithContentsOfURL:bundledTrust] : nil;
        if (trustData.length == 0 ||
            ![trustData writeToURL:guestTrust options:NSDataWritingAtomic error:&trustError]) {
            NSLog(@"[MosaicVFS] impossibile pubblicare il trust store CLI: %@",
                  trustError.localizedDescription ?: @"bundle CA vuoto");
        }
    }

    [self refreshGuestNamespace];
    return self;
}

- (BOOL)ensureDirectoryAtURL:(NSURL*)url {
    NSError* error = nil;
    BOOL ok = [NSFileManager.defaultManager createDirectoryAtURL:url
                                      withIntermediateDirectories:YES
                                                       attributes:nil
                                                            error:&error];
    if (!ok) {
        NSLog(@"[MosaicVFS] impossibile creare %@: %@",
              url.path, error.localizedDescription ?: @"errore sconosciuto");
    }
    return ok;
}

- (BOOL)ensureManagedTextAtURL:(NSURL*)url contents:(NSString*)contents {
    if (url == nil || contents == nil) return NO;
    NSData* desired = [contents dataUsingEncoding:NSUTF8StringEncoding];
    NSData* current = [NSData dataWithContentsOfURL:url];
    if ([current isEqualToData:desired]) return YES;
    NSError* error = nil;
    if (![desired writeToURL:url options:NSDataWritingAtomic error:&error]) {
        NSLog(@"[MosaicVFS] impossibile aggiornare %@: %@",
              url.path, error.localizedDescription ?: @"errore sconosciuto");
        return NO;
    }
    return YES;
}

- (BOOL)ensureManagedExecutableAtURL:(NSURL*)url contents:(NSString*)contents {
    if (![self ensureManagedTextAtURL:url contents:contents]) return NO;
    NSError* error = nil;
    if (![NSFileManager.defaultManager setAttributes:@{ NSFilePosixPermissions: @0555 }
                                               ofItemAtPath:url.path
                                                     error:&error]) {
        NSLog(@"[MosaicVFS] impossibile rendere eseguibile %@: %@",
              url.path, error.localizedDescription ?: @"errore sconosciuto");
        return NO;
    }
    return YES;
}

- (BOOL)ensureManagedSymlinkAtURL:(NSURL*)link destination:(NSString*)destination {
    NSFileManager* fm = NSFileManager.defaultManager;
    NSError* linkError = nil;
    NSString* existing = [fm destinationOfSymbolicLinkAtPath:link.path error:&linkError];
    if (existing != nil) {
        if ([existing isEqualToString:destination]) return YES;
        if (![fm removeItemAtURL:link error:&linkError]) {
            NSLog(@"[MosaicVFS] impossibile aggiornare il symlink %@: %@",
                  link.path, linkError.localizedDescription ?: @"errore sconosciuto");
            return NO;
        }
    } else if ([fm fileExistsAtPath:link.path]) {
        // Never replace a real user-created node with a compatibility alias.
        return YES;
    }

    linkError = nil;
    if (![fm createSymbolicLinkAtPath:link.path withDestinationPath:destination error:&linkError]) {
        NSLog(@"[MosaicVFS] impossibile creare il symlink %@ -> %@: %@",
              link.path, destination, linkError.localizedDescription ?: @"errore sconosciuto");
        return NO;
    }
    return YES;
}

- (void)refreshGuestNamespace {
    NSFileManager* fm = NSFileManager.defaultManager;
    NSURL* root = self.backingRootURL;
    if (root == nil) return;

    NSString* username = MOSAICGuestUsername();
    NSURL* metadata = [root URLByAppendingPathComponent:@".mosaic" isDirectory:YES];
    NSURL* profileMarker = [metadata URLByAppendingPathComponent:@"guest-username" isDirectory:NO];
    [self ensureDirectoryAtURL:metadata];

    NSString* previous = [NSString stringWithContentsOfURL:profileMarker
                                                   encoding:NSUTF8StringEncoding error:nil];
    previous = [previous stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (previous.length > 0) previous = MOSAICNormalizeTerminalUsername(previous);

    NSArray<NSString*>* systemDirectories = @[
        @"Library/Application Support", @"Library/Caches", @"Library/Preferences",
        @"Library/Logs", @"Library/Frameworks", @"Library/Fonts", @"Library/LaunchAgents",
        @"Users", @"home", @"Volumes", @"Network", @"cores", @"mnt",
        @"private/etc/paths.d", @"private/tmp", @"private/var/tmp",
        @"private/var/log", @"private/var/run", @"private/var/db", @"private/var/folders",
        @"private/var/root", @"private/var/empty", @"private/var/spool",
        @"usr/bin", @"usr/sbin", @"usr/share", @"usr/include",
        @"usr/local/bin", @"usr/local/sbin", @"usr/local/lib", @"usr/local/share",
        @"usr/local/include", @"usr/local/etc", @"usr/local/var", @"usr/local/opt",
        @"usr/local/Cellar", @"bin", @"sbin", @"opt",
        @"opt/homebrew/bin", @"opt/homebrew/sbin", @"opt/homebrew/lib",
        @"opt/homebrew/share", @"opt/homebrew/include", @"opt/homebrew/etc", @"opt/homebrew/var",
        @"opt/local/bin", @"opt/local/sbin", @"opt/local/lib", @"opt/local/share", @"opt/local/etc"
    ];
    for (NSString* relative in systemDirectories) {
        [self ensureDirectoryAtURL:[root URLByAppendingPathComponent:relative isDirectory:YES]];
    }

    // Materialize process-runtime primitives so ordinary POSIX discovery
    // (stat/access/X_OK) sees the same commands that the broker can execute.
    // The file is only a namespace marker: spawn/exec is intercepted and
    // dispatched by CommandRuntime, never executed by the iOS kernel.
    NSDictionary<NSString*, NSString*>* virtualSystemExecutables = @{
        @"usr/bin/sandbox-exec": @"MOSAIC_VIRTUAL_EXECUTABLE\nsandbox-exec\n",
    };
    for (NSString* relative in virtualSystemExecutables) {
        [self ensureManagedExecutableAtURL:[root URLByAppendingPathComponent:relative isDirectory:NO]
                                  contents:virtualSystemExecutables[relative]];
    }

    // Reproduce Darwin's userland aliases without exposing the host iOS roots.
    [self ensureManagedSymlinkAtURL:[root URLByAppendingPathComponent:@"etc"] destination:@"private/etc"];
    [self ensureManagedSymlinkAtURL:[root URLByAppendingPathComponent:@"tmp"] destination:@"private/tmp"];
    [self ensureManagedSymlinkAtURL:[root URLByAppendingPathComponent:@"var"] destination:@"private/var"];
    [self ensureManagedSymlinkAtURL:[root URLByAppendingPathComponent:@"Users/Shared"] destination:@"../Shared"];

    NSURL* etc = [root URLByAppendingPathComponent:@"private/etc" isDirectory:YES];
    NSString* passwd = [NSString stringWithFormat:
        @"# Generated by Mosaic. Guest account identity.\n"
         "root:*:0:0:System Administrator:/var/root:/bin/sh\n"
         "daemon:*:1:1:System Services:/var/root:/usr/bin/false\n"
         "nobody:*:-2:-2:Unprivileged User:/var/empty:/usr/bin/false\n"
         "%@:*:501:20:Mosaic Guest User:/Users/%@:/bin/mosaic-sh\n", username, username];
    NSString* group = [NSString stringWithFormat:
        @"# Generated by Mosaic. Guest group database.\n"
         "wheel:*:0:root\n"
         "daemon:*:1:root\n"
         "staff:*:20:root,%@\n"
         "admin:*:80:root,%@\n", username, username];
    [self ensureManagedTextAtURL:[etc URLByAppendingPathComponent:@"passwd"] contents:passwd];
    [self ensureManagedTextAtURL:[etc URLByAppendingPathComponent:@"group"] contents:group];
    [self ensureManagedTextAtURL:[etc URLByAppendingPathComponent:@"hosts"]
                        contents:@"## Mosaic guest hosts\n127.0.0.1 localhost\n::1 localhost\n"];
    [self ensureManagedTextAtURL:[etc URLByAppendingPathComponent:@"shells"]
                        contents:@"/bin/sh\n/bin/bash\n/bin/mosaic-sh\n"];
    [self ensureManagedTextAtURL:[etc URLByAppendingPathComponent:@"paths"]
                        contents:@"/usr/local/bin\n/opt/homebrew/bin\n/usr/bin\n/bin\n/usr/sbin\n/sbin\n"];
    [self ensureManagedTextAtURL:[etc URLByAppendingPathComponent:@"profile"]
                        contents:@"# Mosaic guest system profile\nexport PATH=\"/usr/local/bin:/opt/homebrew/bin:/opt/local/bin:/usr/bin:/bin:/usr/sbin:/sbin:$PATH\"\n"];

    NSURL* users = [root URLByAppendingPathComponent:@"Users" isDirectory:YES];
    NSURL* newHome = [users URLByAppendingPathComponent:username isDirectory:YES];
    if (previous.length > 0 && ![previous isEqualToString:username]) {
        NSURL* oldHome = [users URLByAppendingPathComponent:previous isDirectory:YES];
        BOOL oldExists = [fm fileExistsAtPath:oldHome.path];
        BOOL newExists = [fm fileExistsAtPath:newHome.path];
        if (oldExists && !newExists) {
            NSError* renameError = nil;
            if (![fm moveItemAtURL:oldHome toURL:newHome error:&renameError]) {
                NSLog(@"[MosaicVFS] impossibile rinominare la home guest %@ -> %@: %@",
                      previous, username, renameError.localizedDescription ?: @"errore sconosciuto");
            }
        } else if (oldExists && newExists) {
            NSLog(@"[MosaicVFS] entrambe le home guest %@ e %@ esistono; nessun dato verrà sovrascritto",
                  previous, username);
        }
        NSURL* oldLinuxHome = [[root URLByAppendingPathComponent:@"home" isDirectory:YES]
            URLByAppendingPathComponent:previous isDirectory:NO];
        NSString* oldLink = [fm destinationOfSymbolicLinkAtPath:oldLinuxHome.path error:nil];
        if (oldLink != nil) [fm removeItemAtURL:oldLinuxHome error:nil];
    }

    [self ensureDirectoryAtURL:newHome];
    self.guestUsername = username;
    self.guestHomeURL = newHome;

    NSArray<NSString*>* visibleFileDirectories = @[
        @"Desktop", @"Downloads", @"Movies", @"Music", @"Pictures", @"Projects"
    ];
    for (NSString* name in visibleFileDirectories) {
        [self ensureDirectoryAtURL:[self.filesURL URLByAppendingPathComponent:name isDirectory:YES]];
    }

    NSDictionary<NSString*, NSString*>* homeAliases = @{
        @"Documents": @"../../Files",
        @"Desktop": @"../../Files/Desktop",
        @"Downloads": @"../../Files/Downloads",
        @"Movies": @"../../Files/Movies",
        @"Music": @"../../Files/Music",
        @"Pictures": @"../../Files/Pictures",
        @"Projects": @"../../Files/Projects",
        @"Public": @"../../Shared",
    };
    for (NSString* name in homeAliases) {
        [self ensureManagedSymlinkAtURL:[newHome URLByAppendingPathComponent:name]
                            destination:homeAliases[name]];
    }

    NSArray<NSString*>* homeDirectories = @[
        @"Applications", @"Sites",
        @"Library/Application Support", @"Library/Caches", @"Library/Preferences",
        @"Library/Logs", @"Library/Saved Application State", @"Library/Containers",
        @"Library/Developer", @"Library/LaunchAgents"
    ];
    for (NSString* relative in homeDirectories) {
        [self ensureDirectoryAtURL:[newHome URLByAppendingPathComponent:relative isDirectory:YES]];
    }

    // Before the full namespace existed, /Files was both / and HOME. Preserve
    // those installations by aliasing legacy dot-directories into the new home.
    NSArray<NSURL*>* legacyChildren = [fm contentsOfDirectoryAtURL:self.filesURL
                                        includingPropertiesForKeys:nil
                                                           options:NSDirectoryEnumerationSkipsSubdirectoryDescendants
                                                             error:nil] ?: @[];
    for (NSURL* child in legacyChildren) {
        NSString* name = child.lastPathComponent;
        if (![name hasPrefix:@"."] || [name isEqualToString:@".mosaic"]) continue;
        NSURL* homeChild = [newHome URLByAppendingPathComponent:name isDirectory:YES];
        if (![fm fileExistsAtPath:homeChild.path] &&
            [fm destinationOfSymbolicLinkAtPath:homeChild.path error:nil] == nil) {
            [self ensureManagedSymlinkAtURL:homeChild
                                destination:[@"../../Files" stringByAppendingPathComponent:name]];
        }
    }

    for (NSString* relative in @[ @".config", @".cache", @".local/bin", @".local/share", @".local/state" ]) {
        [self ensureDirectoryAtURL:[newHome URLByAppendingPathComponent:relative isDirectory:YES]];
    }
    NSURL* ssh = [newHome URLByAppendingPathComponent:@".ssh" isDirectory:YES];
    if ([self ensureDirectoryAtURL:ssh]) {
        [fm setAttributes:@{ NSFilePosixPermissions: @0700 } ofItemAtPath:ssh.path error:nil];
    }

    NSURL* linuxHome = [[root URLByAppendingPathComponent:@"home" isDirectory:YES]
        URLByAppendingPathComponent:username isDirectory:NO];
    [self ensureManagedSymlinkAtURL:linuxHome
                        destination:[@"../Users" stringByAppendingPathComponent:username]];

    // Keep old absolute installer paths working while $HOME moves to /Users/<user>.
    for (NSString* name in @[ @".local", @".config", @".cache", @".codex", @".cargo", @".opencode", @".deno", @".bun" ]) {
        NSURL* homeNode = [newHome URLByAppendingPathComponent:name];
        BOOL homeExists = [fm fileExistsAtPath:homeNode.path] ||
                          [fm destinationOfSymbolicLinkAtPath:homeNode.path error:nil] != nil;
        if (!homeExists) continue;
        NSURL* rootAlias = [root URLByAppendingPathComponent:name];
        [self ensureManagedSymlinkAtURL:rootAlias
                            destination:[[[@"Users" stringByAppendingPathComponent:username]
                                stringByAppendingPathComponent:name] copy]];
    }

    NSString* markerText = [username stringByAppendingString:@"\n"];
    [markerText writeToURL:profileMarker atomically:YES encoding:NSUTF8StringEncoding error:nil];
    [self notifyChange];
}

- (NSError*)errorWithCode:(NSInteger)code description:(NSString*)description {
    return [NSError errorWithDomain:@"dev.mosaic.vfs" code:code
                           userInfo:@{ NSLocalizedDescriptionKey: description ?: MOSAICL(@"errors.vfs") }];
}

- (NSString*)normalizedVirtualPath:(NSString*)path {
    NSString* raw = path.length > 0 ? path : @"/";
    if (![raw hasPrefix:@"/"]) raw = [@"/" stringByAppendingString:raw];
    NSArray<NSString*>* parts = [raw pathComponents];
    NSMutableArray<NSString*>* safe = [NSMutableArray array];
    for (NSString* part in parts) {
        if ([part isEqualToString:@"/"] || [part isEqualToString:@"."] || part.length == 0) continue;
        if ([part isEqualToString:@".."]) {
            if (safe.count > 0) [safe removeLastObject];
            continue;
        }
        [safe addObject:part];
    }
    return safe.count == 0 ? @"/" : [@"/" stringByAppendingString:[safe componentsJoinedByString:@"/"]];
}

- (NSURL*)resolvedURL:(NSURL*)url {
    return url.URLByResolvingSymlinksInPath.URLByStandardizingPath;
}

- (BOOL)url:(NSURL*)url isContainedByURL:(NSURL*)root {
    if (url == nil || root == nil) return NO;
    NSString* rootPath = [self resolvedURL:root].path;
    NSString* candidate = [self resolvedURL:url].path;
    if (rootPath.length == 0 || candidate.length == 0) return NO;
    if ([candidate isEqualToString:rootPath]) return YES;
    NSString* prefix = [rootPath stringByAppendingString:@"/"];
    return [candidate hasPrefix:prefix];
}

- (BOOL)isMountRootVirtualPath:(NSString*)path {
    NSString* normalized = [self normalizedVirtualPath:path];
    static NSSet<NSString*>* protectedRoots;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        protectedRoots = [NSSet setWithArray:@[
            @"/", @"/Applications", @"/Files", @"/AppData", @"/Shared",
            @"/Users", @"/Library", @"/private", @"/usr", @"/bin", @"/sbin",
            @"/opt", @"/home", @"/etc", @"/tmp", @"/var", @"/Volumes"
        ]];
    });
    return [protectedRoots containsObject:normalized];
}

- (nullable NSURL*)mountedRootForVirtualPath:(NSString*)path
                                   relative:(NSString* _Nullable * _Nullable)relative
                                       kind:(MosaicVFSLocationKind*)kind {
    NSString* normalized = [self normalizedVirtualPath:path];
    NSArray<NSDictionary*>* mounts = @[
        @{ @"prefix": @"/Applications", @"url": self.applicationsURL,
           @"kind": @(MosaicVFSLocationKindApplications) },
        @{ @"prefix": @"/Files", @"url": self.filesURL,
           @"kind": @(MosaicVFSLocationKindFiles) },
        @{ @"prefix": @"/AppData", @"url": self.appDataURL,
           @"kind": @(MosaicVFSLocationKindAppData) },
        @{ @"prefix": @"/Shared", @"url": self.sharedURL,
           @"kind": @(MosaicVFSLocationKindShared) },
    ];
    for (NSDictionary* mount in mounts) {
        NSString* prefix = mount[@"prefix"];
        if (![normalized isEqualToString:prefix] &&
            ![normalized hasPrefix:[prefix stringByAppendingString:@"/"]]) continue;
        NSString* suffix = [normalized substringFromIndex:prefix.length];
        if ([suffix hasPrefix:@"/"]) suffix = [suffix substringFromIndex:1];
        if (relative != NULL) *relative = suffix;
        if (kind != NULL) *kind = (MosaicVFSLocationKind)[mount[@"kind"] integerValue];
        return mount[@"url"];
    }
    if ([normalized isEqualToString:@"/"]) {
        if (relative != NULL) *relative = @"";
        if (kind != NULL) *kind = MosaicVFSLocationKindRoot;
        return self.backingRootURL;
    }

    // Runtime-only Darwin/Unix namespace. These locations deliberately do not
    // appear as top-level entries in Mosaic Files, but Foundation, terminal and
    // guest applications all resolve them through the same backing root.
    NSString* suffix = [normalized substringFromIndex:1];
    if (relative != NULL) *relative = suffix;
    if (kind != NULL) *kind = MosaicVFSLocationKindOther;
    return self.backingRootURL;
}

- (NSURL* _Nullable)backingURLForVirtualPath:(NSString*)virtualPath error:(NSError**)error {
    NSString* normalized = [self normalizedVirtualPath:virtualPath];
    if ([normalized isEqualToString:@"/"]) return self.backingRootURL;
    NSString* relative = nil;
    MosaicVFSLocationKind kind = MosaicVFSLocationKindOther;
    NSURL* root = [self mountedRootForVirtualPath:normalized relative:&relative kind:&kind];
    if (root == nil) {
        if (error != NULL) *error = [self errorWithCode:1 description:@"Percorso VFS sconosciuto."];
        return nil;
    }
    NSURL* candidate = relative.length > 0 ? [root URLByAppendingPathComponent:relative] : root;
    NSURL* resolved = [self resolvedURL:candidate];
    if (![self url:resolved isContainedByURL:root]) {
        if (error != NULL) *error = [self errorWithCode:2 description:@"Il percorso esce dal mount VFS (anche tramite symlink)."];
        return nil;
    }
    return resolved;
}

- (NSString* _Nullable)virtualPathForBackingURL:(NSURL*)url {
    if (url == nil) return nil;
    NSArray<NSDictionary*>* mounts = @[
        @{ @"prefix": @"/Applications", @"url": self.applicationsURL },
        @{ @"prefix": @"/Files", @"url": self.filesURL },
        @{ @"prefix": @"/AppData", @"url": self.appDataURL },
        @{ @"prefix": @"/Shared", @"url": self.sharedURL },
    ];
    NSURL* resolvedCandidate = [self resolvedURL:url];
    for (NSDictionary* mount in mounts) {
        NSURL* root = mount[@"url"];
        if (![self url:resolvedCandidate isContainedByURL:root]) continue;
        NSString* rootPath = [self resolvedURL:root].path;
        NSString* candidate = resolvedCandidate.path;
        NSString* suffix = candidate.length > rootPath.length
            ? [candidate substringFromIndex:rootPath.length] : @"";
        return [mount[@"prefix"] stringByAppendingString:suffix];
    }
    if ([self url:resolvedCandidate isContainedByURL:self.backingRootURL]) {
        NSString* rootPath = [self resolvedURL:self.backingRootURL].path;
        NSString* candidate = resolvedCandidate.path;
        NSString* suffix = candidate.length > rootPath.length
            ? [candidate substringFromIndex:rootPath.length] : @"";
        return suffix.length > 0 ? suffix : @"/";
    }
    return nil;
}

- (MosaicVFSNode*)syntheticRootNodeNamed:(NSString*)name
                                    path:(NSString*)path
                                     url:(NSURL* _Nullable)url
                                    kind:(MosaicVFSLocationKind)kind
                                readOnly:(BOOL)readOnly
                                  symbol:(NSString*)symbol {
    (void)symbol;
    MosaicVFSNode* node = [[MosaicVFSNode alloc] init];
    node.name = name;
    node.virtualPath = path;
    node.backingURL = url;
    node.directory = YES;
    node.package = NO;
    node.readOnly = readOnly;
    node.locationKind = kind;
    return node;
}

- (NSArray<MosaicVFSNode*>*)rootNodes {
    return @[
        [self syntheticRootNodeNamed:@"Applications" path:@"/Applications" url:self.applicationsURL
                                kind:MosaicVFSLocationKindApplications readOnly:YES symbol:@"square.grid.2x2"],
        [self syntheticRootNodeNamed:@"Files" path:@"/Files" url:self.filesURL
                                kind:MosaicVFSLocationKindFiles readOnly:NO symbol:@"folder"],
        [self syntheticRootNodeNamed:@"App Data" path:@"/AppData" url:self.appDataURL
                                kind:MosaicVFSLocationKindAppData readOnly:NO symbol:@"shippingbox"],
        [self syntheticRootNodeNamed:@"Shared" path:@"/Shared" url:self.sharedURL
                                kind:MosaicVFSLocationKindShared readOnly:NO symbol:@"person.2"],
    ];
}

- (BOOL)isWritableVirtualPath:(NSString*)virtualPath {
    NSString* normalized = [self normalizedVirtualPath:virtualPath];
    if ([normalized isEqualToString:@"/"] || [normalized isEqualToString:@"/Applications"] ||
        [normalized hasPrefix:@"/Applications/"]) return NO;
    // The remaining guest namespace is Mosaic-owned storage. Individual
    // top-level roots are protected from rename/removal separately, while their
    // contents remain writable for package managers, IDEs and desktop apps.
    return YES;
}

- (MosaicVFSNode*)nodeForURL:(NSURL*)url virtualPath:(NSString*)path kind:(MosaicVFSLocationKind)kind {
    NSDictionary* values = [url resourceValuesForKeys:@[
        NSURLIsDirectoryKey, NSURLIsRegularFileKey, NSURLFileSizeKey,
        NSURLContentModificationDateKey, NSURLIsPackageKey
    ] error:nil];
    MosaicVFSNode* node = [[MosaicVFSNode alloc] init];
    node.name = url.lastPathComponent ?: @"";
    node.virtualPath = path;
    node.backingURL = url;
    node.directory = [values[NSURLIsDirectoryKey] boolValue];
    node.package = [values[NSURLIsPackageKey] boolValue] ||
                   [url.pathExtension.lowercaseString isEqualToString:@"app"];
    node.size = [values[NSURLFileSizeKey] unsignedLongLongValue];
    node.modifiedAt = values[NSURLContentModificationDateKey];
    node.locationKind = kind;
    node.readOnly = kind == MosaicVFSLocationKindApplications;
    return node;
}

- (NSArray<MosaicVFSNode*>*)childrenAtVirtualPath:(NSString*)virtualPath error:(NSError**)error {
    NSString* normalized = [self normalizedVirtualPath:virtualPath];
    if ([normalized isEqualToString:@"/"]) return [self rootNodes];
    MosaicVFSLocationKind kind = MosaicVFSLocationKindOther;
    NSString* relative = nil;
    NSURL* mountRoot = [self mountedRootForVirtualPath:normalized relative:&relative kind:&kind];
    NSURL* url = [self backingURLForVirtualPath:normalized error:error];
    if (url == nil || mountRoot == nil) return @[];
    NSNumber* isDirectory = nil;
    [url getResourceValue:&isDirectory forKey:NSURLIsDirectoryKey error:nil];
    if (!isDirectory.boolValue) {
        if (error != NULL) *error = [self errorWithCode:3 description:@"Il percorso non è una cartella."];
        return @[];
    }
    NSArray<NSURL*>* contents = [NSFileManager.defaultManager
        contentsOfDirectoryAtURL:url
        includingPropertiesForKeys:@[ NSURLIsDirectoryKey, NSURLFileSizeKey,
                                      NSURLContentModificationDateKey, NSURLIsPackageKey,
                                      NSURLIsSymbolicLinkKey ]
                           options:NSDirectoryEnumerationSkipsHiddenFiles
                             error:error];
    if (contents == nil) return @[];
    NSMutableArray<MosaicVFSNode*>* nodes = [NSMutableArray arrayWithCapacity:contents.count];
    for (NSURL* child in contents) {
        // A symlink may lexically live inside a mount while resolving outside
        // it. Never expose such an entry to Files or to a VFS mutation API.
        if (![self url:child isContainedByURL:mountRoot]) continue;
        NSString* childPath = [normalized isEqualToString:@"/"]
            ? [@"/" stringByAppendingString:child.lastPathComponent]
            : [normalized stringByAppendingPathComponent:child.lastPathComponent];
        [nodes addObject:[self nodeForURL:[self resolvedURL:child] virtualPath:childPath kind:kind]];
    }
    [nodes sortUsingComparator:^NSComparisonResult(MosaicVFSNode* left, MosaicVFSNode* right) {
        if (left.isDirectory != right.isDirectory) return left.isDirectory ? NSOrderedAscending : NSOrderedDescending;
        return [left.name localizedStandardCompare:right.name];
    }];
    return nodes;
}

- (MosaicVFSNode* _Nullable)nodeAtVirtualPath:(NSString*)virtualPath error:(NSError**)error {
    NSString* normalized = [self normalizedVirtualPath:virtualPath];
    if ([normalized isEqualToString:@"/"]) {
        return [self syntheticRootNodeNamed:@"Mosaic" path:@"/" url:nil
                                       kind:MosaicVFSLocationKindRoot readOnly:YES symbol:@"desktopcomputer"];
    }
    MosaicVFSLocationKind kind = MosaicVFSLocationKindOther;
    NSString* relative = nil;
    NSURL* root = [self mountedRootForVirtualPath:normalized relative:&relative kind:&kind];
    NSURL* url = [self backingURLForVirtualPath:normalized error:error];
    if (url == nil || root == nil) return nil;
    if (![NSFileManager.defaultManager fileExistsAtPath:url.path]) {
        if (error != NULL) *error = [self errorWithCode:4 description:@"Elemento VFS inesistente."];
        return nil;
    }
    if (relative.length == 0) {
        for (MosaicVFSNode* rootNode in self.rootNodes) {
            if ([rootNode.virtualPath isEqualToString:normalized]) return rootNode;
        }
    }
    return [self nodeForURL:url virtualPath:normalized kind:kind];
}

- (BOOL)validateName:(NSString*)name error:(NSError**)error {
    NSString* value = [name stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (value.length == 0 || [value isEqualToString:@"."] || [value isEqualToString:@".."] ||
        [value containsString:@"/"] || [value containsString:@":"]) {
        if (error != NULL) *error = [self errorWithCode:5 description:@"Nome non valido."];
        return NO;
    }
    return YES;
}

- (BOOL)validateWritablePath:(NSString*)path error:(NSError**)error {
    if (![self isWritableVirtualPath:path]) {
        if (error != NULL) *error = [self errorWithCode:6 description:@"Questo mount VFS è di sola lettura."];
        return NO;
    }
    return YES;
}

- (BOOL)validateMutableNodePath:(NSString*)path error:(NSError**)error {
    if (![self validateWritablePath:path error:error]) return NO;
    if ([self isMountRootVirtualPath:path]) {
        if (error != NULL) *error = [self errorWithCode:7 description:@"La radice di un mount VFS non può essere modificata."];
        return NO;
    }
    return YES;
}

- (void)notifyChange {
    [NSNotificationCenter.defaultCenter postNotificationName:MosaicVirtualFileSystemDidChangeNotification object:self];
}

- (BOOL)createDirectoryNamed:(NSString*)name inVirtualDirectory:(NSString*)directoryPath error:(NSError**)error {
    if (![self validateName:name error:error] || ![self validateWritablePath:directoryPath error:error]) return NO;
    NSURL* directory = [self backingURLForVirtualPath:directoryPath error:error];
    if (directory == nil) return NO;
    NSURL* destination = [directory URLByAppendingPathComponent:name isDirectory:YES];
    BOOL ok = [NSFileManager.defaultManager createDirectoryAtURL:destination
                                     withIntermediateDirectories:NO attributes:nil error:error];
    if (ok) [self notifyChange];
    return ok;
}

- (BOOL)renameNodeAtVirtualPath:(NSString*)path toName:(NSString*)newName error:(NSError**)error {
    if (![self validateName:newName error:error] || ![self validateMutableNodePath:path error:error]) return NO;
    NSURL* source = [self backingURLForVirtualPath:path error:error];
    if (source == nil) return NO;
    NSURL* destination = [[source URLByDeletingLastPathComponent] URLByAppendingPathComponent:newName];
    BOOL ok = [NSFileManager.defaultManager moveItemAtURL:source toURL:destination error:error];
    if (ok) [self notifyChange];
    return ok;
}

- (BOOL)removeNodeAtVirtualPath:(NSString*)path error:(NSError**)error {
    if (![self validateMutableNodePath:path error:error]) return NO;
    NSURL* source = [self backingURLForVirtualPath:path error:error];
    if (source == nil) return NO;
    BOOL ok = [NSFileManager.defaultManager removeItemAtURL:source error:error];
    if (ok) [self notifyChange];
    return ok;
}

- (BOOL)copyNodeAtVirtualPath:(NSString*)sourcePath toDirectoryPath:(NSString*)destinationDirectory error:(NSError**)error {
    if ([self isMountRootVirtualPath:sourcePath]) {
        if (error != NULL) *error = [self errorWithCode:8 description:@"La radice di un mount non può essere copiata."];
        return NO;
    }
    if (![self validateWritablePath:destinationDirectory error:error]) return NO;
    NSURL* source = [self backingURLForVirtualPath:sourcePath error:error];
    NSURL* destinationRoot = [self backingURLForVirtualPath:destinationDirectory error:error];
    if (source == nil || destinationRoot == nil) return NO;
    if ([self url:destinationRoot isContainedByURL:source]) {
        if (error != NULL) *error = [self errorWithCode:9 description:@"Una cartella non può essere copiata dentro se stessa."];
        return NO;
    }
    NSURL* destination = [destinationRoot URLByAppendingPathComponent:source.lastPathComponent];
    BOOL ok = [NSFileManager.defaultManager copyItemAtURL:source toURL:destination error:error];
    if (ok) [self notifyChange];
    return ok;
}

- (BOOL)moveNodeAtVirtualPath:(NSString*)sourcePath toDirectoryPath:(NSString*)destinationDirectory error:(NSError**)error {
    if (![self validateMutableNodePath:sourcePath error:error] ||
        ![self validateWritablePath:destinationDirectory error:error]) return NO;
    NSURL* source = [self backingURLForVirtualPath:sourcePath error:error];
    NSURL* destinationRoot = [self backingURLForVirtualPath:destinationDirectory error:error];
    if (source == nil || destinationRoot == nil) return NO;
    if ([self url:destinationRoot isContainedByURL:source]) {
        if (error != NULL) *error = [self errorWithCode:10 description:@"Una cartella non può essere spostata dentro se stessa."];
        return NO;
    }
    NSURL* destination = [destinationRoot URLByAppendingPathComponent:source.lastPathComponent];
    BOOL ok = [NSFileManager.defaultManager moveItemAtURL:source toURL:destination error:error];
    if (ok) [self notifyChange];
    return ok;
}

@end

NS_ASSUME_NONNULL_END
