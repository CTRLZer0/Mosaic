/*
 * Mosaic — runtime/toolchain package manager implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Bootstrap, dependency graph resolution and automatic updates.
 * Changelog:
 * - 2026-08-29: require curl, POSIX tools and POSIX shell for bootstrap completion.
 * - 2026-08-29: pin installed packages to source IDs for automatic update provenance.
 * - 2026-08-29: reserve org.mosaic.* for the built-in source and clean legacy duplicates.
 * - 2026-08-29: auto-update third-party packages only after explicit installation.
 * - 2026-08-29: force a catalog check while mandatory bootstrap infrastructure is missing.
 * - 2026-08-29: check only due sources during automatic synchronization.
 * - 2026-08-30: resolve user-facing package names against all enabled catalogs.
 * - 2026-08-29: add de-duplicated batch installs for selectable onboarding.
 */
#import "MosaicToolchainManager.h"
#import "MosaicRuntimeUpdateService.h"

#include <mosaic/runtime/RuntimePackage.h>

#ifndef MOSAIC_DEFAULT_TOOLCHAIN_CATALOG_URL
#define MOSAIC_DEFAULT_TOOLCHAIN_CATALOG_URL \
    "https://github.com/CTRLZer0/Mosaic-Packages/releases/download/runtime-catalog/catalog.txt"
#endif

NSString* const MOSAICBootstrapCurlPackageID = @"org.mosaic.runtime.curl";
NSString* const MOSAICBootstrapPOSIXToolsPackageID = @"org.mosaic.runtime.posix-tools";
NSString* const MOSAICBootstrapPOSIXShellPackageID = @"org.mosaic.runtime.posix-shell";
static NSString* const kMosaicOfficialSourceIdentifier = @"dev.mosaic.source.official";
static NSString* const kMosaicReservedPackagePrefix = @"org.mosaic.";
static NSString* const kMosaicPackageSourceBindingsKey = @"MosaicToolchainPackageSourceBindingsV1";

NS_ASSUME_NONNULL_BEGIN

static NSError* ToolchainError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:@"dev.mosaic.toolchains" code:code userInfo:@{
        NSLocalizedDescriptionKey : message ?: @"Errore toolchain Mosaic."
    }];
}

static NSArray<NSString*>* MosaicCommandsFromManifestText(NSString* manifestText) {
    if (manifestText.length == 0) return @[];
    mosaic::runtime::RuntimePackageManifest manifest;
    const auto status = mosaic::runtime::parseRuntimePackageManifest(
        manifestText.UTF8String, manifest);
    if (!status) return @[];
    NSMutableArray<NSString*>* commands = [NSMutableArray arrayWithCapacity:manifest.commands.size()];
    for (const std::string& command : manifest.commands) {
        NSString* value = [NSString stringWithUTF8String:command.c_str()];
        if (value.length > 0) [commands addObject:value];
    }
    return commands;
}

static NSArray<NSString*>* MosaicBootstrapPackageIDs(void) {
    return @[
        MOSAICBootstrapCurlPackageID,
        MOSAICBootstrapPOSIXToolsPackageID,
        MOSAICBootstrapPOSIXShellPackageID,
    ];
}

static NSDictionary<NSString*, NSString*>* MosaicKnownPackageAliases(void) {
    static NSDictionary<NSString*, NSString*>* aliases;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        aliases = @{
            @"curl" : MOSAICBootstrapCurlPackageID,
            @"posix-tools" : MOSAICBootstrapPOSIXToolsPackageID,
            @"posix-shell" : MOSAICBootstrapPOSIXShellPackageID,
            @"sh" : MOSAICBootstrapPOSIXShellPackageID,
            @"archive-tools" : @"org.mosaic.tool.archive-tools",
            @"node" : @"org.mosaic.runtime.node",
            @"python" : @"org.mosaic.runtime.python",
            @"bun" : @"org.mosaic.runtime.bun",
            @"clang" : @"org.mosaic.toolchain.clang",
            @"rust" : @"org.mosaic.toolchain.rust",
        };
    });
    return aliases;
}

@interface MosaicToolchainManager ()
@end

@implementation MosaicToolchainManager

+ (instancetype)sharedManager {
    static MosaicToolchainManager* manager;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ manager = [[MosaicToolchainManager alloc] init]; });
    return manager;
}

- (instancetype)init {
    self = [super init];
    if (self) {
        MosaicRuntimeUpdateService* service = MosaicRuntimeUpdateService.sharedService;
        NSString* source = [NSString stringWithUTF8String:MOSAIC_DEFAULT_TOOLCHAIN_CATALOG_URL];
        NSURL* officialURL = [NSURL URLWithString:source];

        // The pre-multi-source build persisted the default catalog as an
        // ordinary user source. Remove that exact migrated duplicate before
        // creating the immutable official entry.
        for (MOSAICRuntimeSource* existing in service.sources) {
            if (!existing.isBuiltIn &&
                [existing.catalogURL.absoluteString isEqualToString:officialURL.absoluteString]) {
                [service removeSourceIdentifier:existing.identifier error:nil];
            }
        }
        [service ensureBuiltInSourceWithName:@"Mosaic Official" catalogURL:officialURL];
    }
    return self;
}

- (BOOL)isBootstrapComplete {
    MosaicRuntimeUpdateService* service = MosaicRuntimeUpdateService.sharedService;
    for (NSString* packageID in MosaicBootstrapPackageIDs()) {
        if ([service activeVersionForPackageID:packageID].length == 0) return NO;
    }
    return YES;
}

- (nullable mosaic::runtime::RuntimePackageManifest*)manifestForInfo:
    (MOSAICRuntimeUpdateInfo*)info storage:(mosaic::runtime::RuntimePackageManifest&)storage {
    if (info.manifestText.length == 0) return nullptr;
    const auto status = mosaic::runtime::parseRuntimePackageManifest(info.manifestText.UTF8String, storage);
    return status ? &storage : nullptr;
}

- (BOOL)isTrustedPackageInfo:(MOSAICRuntimeUpdateInfo*)info {
    if (![info.packageID hasPrefix:kMosaicReservedPackagePrefix]) return YES;
    return [info.sourceIdentifier isEqualToString:kMosaicOfficialSourceIdentifier];
}

- (nullable NSString*)boundSourceForPackageID:(NSString*)packageID {
    if (packageID.length == 0) return nil;
    @synchronized(self) {
        NSDictionary* bindings = [NSUserDefaults.standardUserDefaults
            dictionaryForKey:kMosaicPackageSourceBindingsKey];
        NSString* value = [bindings[packageID] isKindOfClass:NSString.class] ? bindings[packageID] : nil;
        return value.length > 0 ? value : nil;
    }
}

- (void)bindPackageInfoToSource:(MOSAICRuntimeUpdateInfo*)info {
    if (info.packageID.length == 0 || info.sourceIdentifier.length == 0) return;
    @synchronized(self) {
        NSDictionary* stored = [NSUserDefaults.standardUserDefaults
            dictionaryForKey:kMosaicPackageSourceBindingsKey];
        NSMutableDictionary* bindings = stored != nil ? [stored mutableCopy] : [NSMutableDictionary dictionary];
        bindings[info.packageID] = info.sourceIdentifier;
        [NSUserDefaults.standardUserDefaults setObject:bindings forKey:kMosaicPackageSourceBindingsKey];
    }
}

- (BOOL)sourceBindingAllowsAutomaticUpdate:(MOSAICRuntimeUpdateInfo*)info {
    if (info.installedVersion.length == 0) return NO;
    NSString* bound = [self boundSourceForPackageID:info.packageID];
    if (bound.length > 0) return [bound isEqualToString:info.sourceIdentifier];

    // Packages installed before source pinning have no provenance metadata.
    // Only the built-in source may adopt those automatically; third-party
    // packages require one explicit user-driven install/update to establish a pin.
    return [info.sourceIdentifier isEqualToString:kMosaicOfficialSourceIdentifier];
}

- (nullable NSArray<MOSAICRuntimeUpdateInfo*>*)resolveInstallOrderForPackageID:(NSString*)packageID
                                                                        infos:(NSArray<MOSAICRuntimeUpdateInfo*>*)infos
                                                                        error:(NSError**)error {
    NSMutableDictionary<NSString*, MOSAICRuntimeUpdateInfo*>* byID = [NSMutableDictionary dictionary];
    for (MOSAICRuntimeUpdateInfo* info in infos) {
        if (info.packageID.length > 0) byID[info.packageID] = info;
    }
    if (byID[packageID] == nil) {
        if (error != nullptr) *error = ToolchainError(1,
            [NSString stringWithFormat:@"Package %@ non presente nelle sorgenti abilitate.", packageID]);
        return nil;
    }

    NSMutableSet<NSString*>* visiting = [NSMutableSet set];
    NSMutableSet<NSString*>* visited = [NSMutableSet set];
    NSMutableArray<MOSAICRuntimeUpdateInfo*>* order = [NSMutableArray array];
    __block NSError* graphError = nil;

    __block BOOL (^visit)(NSString*);
    visit = ^BOOL(NSString* currentID) {
        if ([visited containsObject:currentID]) return YES;
        if ([visiting containsObject:currentID]) {
            graphError = ToolchainError(2,
                [NSString stringWithFormat:@"Dipendenza ciclica rilevata in %@.", currentID]);
            return NO;
        }
        MOSAICRuntimeUpdateInfo* info = byID[currentID];
        if (info == nil) {
            graphError = ToolchainError(3,
                [NSString stringWithFormat:@"Dipendenza %@ assente dalle sorgenti abilitate.", currentID]);
            return NO;
        }
        if (![self isTrustedPackageInfo:info]) {
            graphError = ToolchainError(7,
                [NSString stringWithFormat:@"%@ usa il namespace riservato org.mosaic.* da una sorgente non ufficiale.", currentID]);
            return NO;
        }
        [visiting addObject:currentID];
        mosaic::runtime::RuntimePackageManifest manifest;
        if ([self manifestForInfo:info storage:manifest] == nullptr) {
            graphError = ToolchainError(4,
                [NSString stringWithFormat:@"Manifest non valido per %@.", currentID]);
            return NO;
        }
        for (const std::string& dependency : manifest.dependencies) {
            NSString* dependencyID = [NSString stringWithUTF8String:dependency.c_str()];
            if (!visit(dependencyID)) return NO;
        }
        [visiting removeObject:currentID];
        [visited addObject:currentID];
        [order addObject:info];
        return YES;
    };

    if (!visit(packageID)) {
        if (error != nullptr) *error = graphError ?: ToolchainError(5, @"Risoluzione dipendenze fallita.");
        return nil;
    }
    return order;
}

- (void)installOrder:(NSArray<MOSAICRuntimeUpdateInfo*>*)order
                index:(NSUInteger)index
           completion:(void (^)(NSError* _Nullable))completion {
    if (index >= order.count) { completion(nil); return; }
    MOSAICRuntimeUpdateInfo* info = order[index];
    if (!info.isUpdateAvailable && info.installedVersion.length > 0) {
        [self installOrder:order index:index + 1 completion:completion];
        return;
    }
    [MosaicRuntimeUpdateService.sharedService installUpdate:info completion:^(NSError* error) {
        if (error != nil) { completion(error); return; }
        [self bindPackageInfoToSource:info];
        [self installOrder:order index:index + 1 completion:completion];
    }];
}

- (void)installPackageID:(NSString*)packageID
              completion:(void (^)(NSError* _Nullable))completion {
    [self installPackageIDs:@[ packageID ] completion:completion];
}

- (void)installPackageNames:(NSArray<NSString*>*)names
                  completion:(void (^)(NSError* _Nullable))completion {
    if (names.count == 0) { completion(ToolchainError(11, @"Nessun package specificato.")); return; }

    // An already active package is a successful no-op even when the catalog is
    // offline. This is important for the bootstrap packages: the first command
    // can use the signed bundle without making a network request just to prove
    // that curl is already installed.
    MosaicRuntimeUpdateService* service = MosaicRuntimeUpdateService.sharedService;
    NSDictionary<NSString*, NSString*>* aliases = MosaicKnownPackageAliases();
    BOOL allRequestedPackagesAreActive = YES;
    for (NSString* requested in names) {
        NSString* trimmed = [requested stringByTrimmingCharactersInSet:
            NSCharacterSet.whitespaceAndNewlineCharacterSet];
        NSString* candidate = aliases[trimmed.lowercaseString] ?: trimmed;
        if ([service activeVersionForPackageID:candidate].length == 0) {
            allRequestedPackagesAreActive = NO;
            break;
        }
    }
    if (allRequestedPackagesAreActive) { completion(nil); return; }

    [service
        checkForUpdatesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* infos, NSError* error) {
        if (error != nil) { completion(error); return; }

        NSMutableDictionary<NSString*, MOSAICRuntimeUpdateInfo*>* byKey = [NSMutableDictionary dictionary];
        for (MOSAICRuntimeUpdateInfo* info in infos) {
            NSArray<NSString*>* keys = @[
                info.packageID ?: @"",
                info.displayName ?: @"",
                info.packageID.pathExtension ?: @"",
            ];
            for (NSString* key in keys) {
                if (key.length > 0) byKey[key.lowercaseString] = info;
            }
            for (NSString* command in MosaicCommandsFromManifestText(info.manifestText)) {
                if (command.length > 0) byKey[command.lowercaseString] = info;
            }
        }

        NSMutableArray<NSString*>* resolved = [NSMutableArray array];
        NSMutableSet<NSString*>* seen = [NSMutableSet set];
        for (NSString* requested in names) {
            NSString* trimmed = [requested stringByTrimmingCharactersInSet:
                NSCharacterSet.whitespaceAndNewlineCharacterSet];
            if (trimmed.length == 0) {
                completion(ToolchainError(12, @"Nome package vuoto."));
                return;
            }
            MOSAICRuntimeUpdateInfo* info = byKey[trimmed.lowercaseString];
            if (info == nil) {
                // Common aliases are intentionally limited to packages whose
                // IDs are reserved by the official Mosaic source. Third-party
                // names must be advertised by their own catalog manifest.
                NSString* aliasID = MosaicKnownPackageAliases()[trimmed.lowercaseString];
                if (aliasID.length > 0) info = byKey[aliasID.lowercaseString];
            }
            if (info == nil) {
                completion(ToolchainError(13, [NSString stringWithFormat:
                    @"Package %@ non trovato nei cataloghi abilitati. Le bottiglie Homebrew macOS non sono compatibili con iPadOS: serve un artefatto Mosaic iOS.", trimmed]));
                return;
            }
            if (![seen containsObject:info.packageID]) {
                [seen addObject:info.packageID];
                [resolved addObject:info.packageID];
            }
        }
        [self installPackageIDs:resolved completion:completion];
    }];
}

- (void)installPackageIDs:(NSArray<NSString*>*)packageIDs
               completion:(void (^)(NSError* _Nullable))completion {
    if (packageIDs.count == 0) { completion(nil); return; }
    [MosaicRuntimeUpdateService.sharedService
        checkForUpdatesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* infos, NSError* error) {
        if (error != nil) { completion(error); return; }
        NSMutableArray<MOSAICRuntimeUpdateInfo*>* combined = [NSMutableArray array];
        NSMutableSet<NSString*>* seen = [NSMutableSet set];
        for (NSString* packageID in packageIDs) {
            NSError* graphError = nil;
            NSArray<MOSAICRuntimeUpdateInfo*>* order =
                [self resolveInstallOrderForPackageID:packageID infos:infos error:&graphError];
            if (order == nil) {
                completion(graphError ?: ToolchainError(6, @"Installazione package fallita."));
                return;
            }
            for (MOSAICRuntimeUpdateInfo* info in order) {
                if ([seen containsObject:info.packageID]) continue;
                [seen addObject:info.packageID];
                [combined addObject:info];
            }
        }
        [self installOrder:combined index:0 completion:completion];
    }];
}

- (void)ensureBootstrapWithCompletion:(void (^)(NSError* _Nullable))completion {
    [self installPackageIDs:MosaicBootstrapPackageIDs() completion:completion];
}

- (BOOL)automaticOrderIsSafe:(NSArray<MOSAICRuntimeUpdateInfo*>*)order error:(NSError**)error {
    for (MOSAICRuntimeUpdateInfo* info in order) {
        if (![self isTrustedPackageInfo:info]) {
            if (error != nullptr) *error = ToolchainError(8, @"Dipendenza automatica da namespace non attendibile.");
            return NO;
        }

        if (info.installedVersion.length > 0) {
            if (![self sourceBindingAllowsAutomaticUpdate:info]) {
                if (error != nullptr) *error = ToolchainError(9,
                    [NSString stringWithFormat:@"%@ è installato da una sorgente diversa; richiede conferma manuale.", info.packageID]);
                return NO;
            }
            continue;
        }

        // Automatic updates must not silently introduce a missing executable
        // dependency from a third-party source. A user-driven install can
        // approve it and establish the source pin.
        if (![info.sourceIdentifier isEqualToString:kMosaicOfficialSourceIdentifier]) {
            if (error != nullptr) *error = ToolchainError(10,
                [NSString stringWithFormat:@"Nuova dipendenza %@ da sorgente terza: installazione manuale richiesta.", info.packageID]);
            return NO;
        }
    }
    return YES;
}

- (void)installAutomaticPackagesFromInfos:(NSArray<MOSAICRuntimeUpdateInfo*>*)infos
                             sourceErrors:(NSArray<NSError*>*)sourceErrors
                               completion:(void (^)(NSArray<NSError*>*))completion {
    if (infos.count == 0) {
        completion(sourceErrors ?: @[]);
        return;
    }

    NSMutableOrderedSet<NSString*>* targets = [NSMutableOrderedSet orderedSet];
    for (MOSAICRuntimeUpdateInfo* info in infos) {
        if (![self isTrustedPackageInfo:info]) continue;
        mosaic::runtime::RuntimePackageManifest manifest;
        if ([self manifestForInfo:info storage:manifest] == nullptr || !manifest.autoUpdate) continue;

        const BOOL alreadyInstalledFromThisSource = [self sourceBindingAllowsAutomaticUpdate:info];
        const BOOL trustedBootstrap = manifest.bootstrapRequired &&
            [info.sourceIdentifier isEqualToString:kMosaicOfficialSourceIdentifier];

        // A third-party source can advertise updates, but it cannot cause a
        // never-requested executable package to appear just by setting
        // auto_update=true. Once a user installs that package explicitly,
        // normal automatic updates are allowed only from the pinned source.
        if (alreadyInstalledFromThisSource || trustedBootstrap) [targets addObject:info.packageID];
    }

    NSMutableArray<NSError*>* errors = [sourceErrors mutableCopy] ?: [NSMutableArray array];
    __block void (^installNext)(NSUInteger);
    installNext = ^(NSUInteger index) {
        if (index >= targets.count) { completion(errors); return; }
        NSString* packageID = targets[index];
        NSError* graphError = nil;
        NSArray<MOSAICRuntimeUpdateInfo*>* order =
            [self resolveInstallOrderForPackageID:packageID infos:infos error:&graphError];
        if (order == nil) {
            if (graphError != nil) [errors addObject:graphError];
            installNext(index + 1);
            return;
        }
        NSError* safetyError = nil;
        if (![self automaticOrderIsSafe:order error:&safetyError]) {
            if (safetyError != nil) [errors addObject:safetyError];
            installNext(index + 1);
            return;
        }
        [self installOrder:order index:0 completion:^(NSError* installError) {
            if (installError != nil) [errors addObject:installError];
            installNext(index + 1);
        }];
    };
    installNext(0);
}

- (void)synchronizeAutomaticPackagesWithCompletion:
    (void (^)(NSArray<NSError*>* errors))completion {
    MosaicRuntimeUpdateService* service = MosaicRuntimeUpdateService.sharedService;

    // The complete bootstrap set is mandatory infrastructure but remains
    // non-blocking. If any member is missing (including after an interrupted
    // first install), bypass the periodic interval once so the official source
    // can repair curl + POSIX tools + the shell immediately in background.
    if (!self.isBootstrapComplete) {
        [service checkForUpdatesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* infos, NSError* error) {
            NSArray<NSError*>* errors = error != nil ? @[ error ] : @[];
            [self installAutomaticPackagesFromInfos:infos sourceErrors:errors completion:completion];
        }];
        return;
    }

    [service checkDueSourcesWithCompletion:^(NSArray<MOSAICRuntimeUpdateInfo*>* infos,
                                              NSArray<NSError*>* sourceErrors) {
        [self installAutomaticPackagesFromInfos:infos sourceErrors:sourceErrors completion:completion];
    }];
}

@end

NS_ASSUME_NONNULL_END
