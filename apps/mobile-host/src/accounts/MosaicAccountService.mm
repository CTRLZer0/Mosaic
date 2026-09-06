/*
 * Mosaic — account provider infrastructure.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: provider registry and Keychain credential storage.
 * Changelog:
 * - 2026-08-28: move concrete provider adapters out of the account core.
 * - 2026-08-28: make provider metadata/capabilities fully generic.
 * - 2026-08-28: initial implementation.
 */
#import "MosaicAccountService.h"

#import <Security/Security.h>
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

NSNotificationName const MOSAICAccountStateDidChangeNotification =
    @"MOSAICAccountStateDidChangeNotification";

static NSString* const kAccountKeychainService = @"dev.mosaic.accounts";

@implementation MOSAICAccountProviderDescriptor

- (instancetype)init {
    self = [super init];
    if (self) {
        _identifier = @"";
        _displayName = @"";
        _systemImageName = @"link.circle.fill";
        _summary = @"";
        _capabilities = MOSAICAccountProviderCapabilityIdentity;
        _configurationReady = NO;
        _sortPriority = 100;
    }
    return self;
}

- (id)copyWithZone:(NSZone* _Nullable)zone {
    MOSAICAccountProviderDescriptor* copy = [[[self class] allocWithZone:zone] init];
    copy.identifier = self.identifier;
    copy.displayName = self.displayName;
    copy.systemImageName = self.systemImageName;
    copy.summary = self.summary;
    copy.capabilities = self.capabilities;
    copy.configurationReady = self.configurationReady;
    copy.sortPriority = self.sortPriority;
    return copy;
}

@end

@implementation MOSAICAccountSnapshot

- (instancetype)init {
    self = [super init];
    if (self) {
        _providerIdentifier = @"";
        _providerDisplayName = @"";
        _state = MOSAICAccountConnectionStateDisconnected;
        _configurationReady = NO;
        _attributes = @{};
    }
    return self;
}

- (id)copyWithZone:(NSZone* _Nullable)zone {
    MOSAICAccountSnapshot* copy = [[[self class] allocWithZone:zone] init];
    copy.providerIdentifier = self.providerIdentifier;
    copy.providerDisplayName = self.providerDisplayName;
    copy.state = self.state;
    copy.configurationReady = self.configurationReady;
    copy.externalUserID = self.externalUserID;
    copy.displayName = self.displayName;
    copy.avatarURLString = self.avatarURLString;
    copy.lastSyncAt = self.lastSyncAt;
    copy.attributes = self.attributes;
    copy.lastError = self.lastError;
    return copy;
}

@end

@interface MOSAICKeychainAccountCredentialStore : NSObject <MOSAICAccountCredentialStore>
@end

@implementation MOSAICKeychainAccountCredentialStore

- (NSString*)accountNameForProvider:(NSString*)providerIdentifier key:(NSString*)key {
    return [NSString stringWithFormat:@"%@.%@", providerIdentifier, key];
}

- (nullable NSData*)credentialDataForProvider:(NSString*)providerIdentifier
                                          key:(NSString*)key
                                        error:(NSError**)error {
    NSDictionary* query = @{
        (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService : kAccountKeychainService,
        (__bridge id)kSecAttrAccount : [self accountNameForProvider:providerIdentifier key:key],
        (__bridge id)kSecReturnData : @YES,
        (__bridge id)kSecMatchLimit : (__bridge id)kSecMatchLimitOne,
    };
    CFTypeRef result = NULL;
    OSStatus status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &result);
    if (status == errSecItemNotFound) return nil;
    if (status != errSecSuccess) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:NSOSStatusErrorDomain code:status userInfo:nil];
        }
        return nil;
    }
    return CFBridgingRelease(result);
}

- (BOOL)setCredentialData:(NSData*)data
              forProvider:(NSString*)providerIdentifier
                      key:(NSString*)key
                    error:(NSError**)error {
    NSString* account = [self accountNameForProvider:providerIdentifier key:key];
    NSDictionary* query = @{
        (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService : kAccountKeychainService,
        (__bridge id)kSecAttrAccount : account,
    };
    NSDictionary* attributes = @{
        (__bridge id)kSecValueData : data,
        (__bridge id)kSecAttrAccessible : (__bridge id)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly,
    };
    OSStatus status = SecItemUpdate((__bridge CFDictionaryRef)query,
                                    (__bridge CFDictionaryRef)attributes);
    if (status == errSecItemNotFound) {
        NSMutableDictionary* insert = [query mutableCopy];
        [insert addEntriesFromDictionary:attributes];
        status = SecItemAdd((__bridge CFDictionaryRef)insert, NULL);
    }
    if (status != errSecSuccess && error != NULL) {
        *error = [NSError errorWithDomain:NSOSStatusErrorDomain code:status userInfo:nil];
    }
    return status == errSecSuccess;
}

- (BOOL)removeCredentialsForProvider:(NSString*)providerIdentifier error:(NSError**)error {
    NSString* prefix = [providerIdentifier stringByAppendingString:@"."];
    NSDictionary* query = @{
        (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService : kAccountKeychainService,
        (__bridge id)kSecReturnAttributes : @YES,
        (__bridge id)kSecMatchLimit : (__bridge id)kSecMatchLimitAll,
    };
    CFTypeRef result = NULL;
    OSStatus status = SecItemCopyMatching((__bridge CFDictionaryRef)query, &result);
    if (status == errSecItemNotFound) return YES;
    if (status != errSecSuccess) {
        if (error != NULL) *error = [NSError errorWithDomain:NSOSStatusErrorDomain code:status userInfo:nil];
        return NO;
    }
    NSArray<NSDictionary*>* items = CFBridgingRelease(result);
    for (NSDictionary* item in items) {
        NSString* account = item[(__bridge id)kSecAttrAccount];
        if (![account hasPrefix:prefix]) continue;
        NSDictionary* deleteQuery = @{
            (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
            (__bridge id)kSecAttrService : kAccountKeychainService,
            (__bridge id)kSecAttrAccount : account,
        };
        OSStatus deleteStatus = SecItemDelete((__bridge CFDictionaryRef)deleteQuery);
        if (deleteStatus != errSecSuccess && deleteStatus != errSecItemNotFound) {
            if (error != NULL) {
                *error = [NSError errorWithDomain:NSOSStatusErrorDomain code:deleteStatus userInfo:nil];
            }
            return NO;
        }
    }
    return YES;
}

@end

@interface MOSAICAccountService ()
@property(nonatomic, strong) dispatch_queue_t stateQueue;
@property(nonatomic, strong) id<MOSAICAccountCredentialStore> credentialStore;
@property(nonatomic, strong) NSMutableDictionary<NSString*, id<MOSAICAccountProviderAdapter>>* adapters;
@property(nonatomic, strong) NSMutableDictionary<NSString*, MOSAICAccountSnapshot*>* snapshots;
@end

@implementation MOSAICAccountService

+ (instancetype)sharedService {
    static MOSAICAccountService* service;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        service = [[MOSAICAccountService alloc] initPrivate];
    });
    return service;
}

- (instancetype)initPrivate {
    self = [super init];
    if (!self) return nil;
    _stateQueue = dispatch_queue_create("dev.mosaic.account.state", DISPATCH_QUEUE_SERIAL);
    _credentialStore = [[MOSAICKeychainAccountCredentialStore alloc] init];
    _adapters = [NSMutableDictionary dictionary];
    _snapshots = [NSMutableDictionary dictionary];
    return self;
}

- (instancetype)init {
    return [MOSAICAccountService sharedService];
}

- (void)registerAdapter:(id<MOSAICAccountProviderAdapter>)adapter {
    MOSAICAccountProviderDescriptor* descriptor = [adapter.descriptor copy];
    if (descriptor.identifier.length == 0 || descriptor.displayName.length == 0) return;
    dispatch_sync(self.stateQueue, ^{
        self.adapters[descriptor.identifier] = adapter;
        MOSAICAccountSnapshot* existing = self.snapshots[descriptor.identifier];
        MOSAICAccountSnapshot* snapshot = existing ?: [[MOSAICAccountSnapshot alloc] init];
        snapshot.providerIdentifier = descriptor.identifier;
        snapshot.providerDisplayName = descriptor.displayName;
        snapshot.configurationReady = descriptor.configurationReady;
        self.snapshots[descriptor.identifier] = snapshot;
    });
}

- (NSArray<MOSAICAccountProviderDescriptor*>*)providerDescriptors {
    __block NSArray<MOSAICAccountProviderDescriptor*>* result = nil;
    dispatch_sync(self.stateQueue, ^{
        NSMutableArray* descriptors = [NSMutableArray arrayWithCapacity:self.adapters.count];
        for (id<MOSAICAccountProviderAdapter> adapter in self.adapters.allValues) {
            [descriptors addObject:[adapter.descriptor copy]];
        }
        [descriptors sortUsingComparator:^NSComparisonResult(MOSAICAccountProviderDescriptor* left,
                                                              MOSAICAccountProviderDescriptor* right) {
            if (left.sortPriority != right.sortPriority) {
                return left.sortPriority < right.sortPriority ? NSOrderedAscending : NSOrderedDescending;
            }
            return [left.displayName localizedCaseInsensitiveCompare:right.displayName];
        }];
        result = [descriptors copy];
    });
    return result;
}

- (nullable MOSAICAccountProviderDescriptor*)descriptorForProvider:(NSString*)providerIdentifier {
    __block MOSAICAccountProviderDescriptor* descriptor = nil;
    dispatch_sync(self.stateQueue, ^{
        descriptor = [self.adapters[providerIdentifier].descriptor copy];
    });
    return descriptor;
}

- (nullable id<MOSAICAccountProviderAdapter>)adapterForProvider:(NSString*)providerIdentifier {
    __block id<MOSAICAccountProviderAdapter> adapter = nil;
    dispatch_sync(self.stateQueue, ^{
        adapter = self.adapters[providerIdentifier];
    });
    return adapter;
}

- (nullable MOSAICAccountSnapshot*)snapshotForProvider:(NSString*)providerIdentifier {
    __block MOSAICAccountSnapshot* result = nil;
    dispatch_sync(self.stateQueue, ^{
        result = [self.snapshots[providerIdentifier] copy];
    });
    return result;
}

- (void)publishSnapshot:(MOSAICAccountSnapshot*)snapshot {
    dispatch_async(self.stateQueue, ^{
        self.snapshots[snapshot.providerIdentifier] = [snapshot copy];
        MOSAICAccountSnapshot* published = [snapshot copy];
        dispatch_async(dispatch_get_main_queue(), ^{
            [NSNotificationCenter.defaultCenter
                postNotificationName:MOSAICAccountStateDidChangeNotification
                              object:self
                            userInfo:@{ @"snapshot" : published }];
        });
    });
}

- (void)connectProvider:(NSString*)providerIdentifier
          fromPresenter:(UIViewController*)presenter
             completion:(void (^_Nullable)(MOSAICAccountSnapshot* _Nullable,
                                            NSError* _Nullable))completion {
    id<MOSAICAccountProviderAdapter> adapter = [self adapterForProvider:providerIdentifier];
    if (adapter == nil) {
        NSError* error = [NSError errorWithDomain:@"dev.mosaic.account" code:404
                                         userInfo:@{NSLocalizedDescriptionKey : MOSAICL(@"account.service.unknown_account_provider")}];
        if (completion) completion(nil, error);
        return;
    }
    MOSAICAccountProviderDescriptor* descriptor = [adapter.descriptor copy];

    MOSAICAccountSnapshot* connecting = [self snapshotForProvider:providerIdentifier];
    connecting.state = MOSAICAccountConnectionStateConnecting;
    connecting.lastError = nil;
    [self publishSnapshot:connecting];

    [adapter connectFromPresenter:presenter
                  credentialStore:self.credentialStore
                       completion:^(MOSAICAccountSnapshot* snapshot, NSError* error) {
        MOSAICAccountSnapshot* finalSnapshot = snapshot ?: [connecting copy];
        finalSnapshot.providerIdentifier = descriptor.identifier;
        finalSnapshot.providerDisplayName = descriptor.displayName;
        finalSnapshot.configurationReady = descriptor.configurationReady;
        if (error != nil) {
            finalSnapshot.state = MOSAICAccountConnectionStateError;
            finalSnapshot.lastError = error.localizedDescription;
        } else {
            finalSnapshot.state = MOSAICAccountConnectionStateConnected;
            finalSnapshot.lastError = nil;
            finalSnapshot.lastSyncAt = NSDate.date;
        }
        [self publishSnapshot:finalSnapshot];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) completion([finalSnapshot copy], error);
        });
    }];
}

- (void)disconnectProvider:(NSString*)providerIdentifier
                completion:(void (^_Nullable)(NSError* _Nullable))completion {
    id<MOSAICAccountProviderAdapter> adapter = [self adapterForProvider:providerIdentifier];
    if (adapter == nil) {
        if (completion) completion(nil);
        return;
    }
    [adapter disconnectWithCredentialStore:self.credentialStore
                                completion:^(NSError* error) {
        MOSAICAccountSnapshot* snapshot = [self snapshotForProvider:providerIdentifier];
        snapshot.state = error == nil ? MOSAICAccountConnectionStateDisconnected
                                      : MOSAICAccountConnectionStateError;
        snapshot.externalUserID = nil;
        snapshot.displayName = nil;
        snapshot.avatarURLString = nil;
        snapshot.lastSyncAt = nil;
        snapshot.attributes = @{};
        snapshot.lastError = error.localizedDescription;
        [self publishSnapshot:snapshot];
        dispatch_async(dispatch_get_main_queue(), ^{
            if (completion) completion(error);
        });
    }];
}

@end

NS_ASSUME_NONNULL_END
