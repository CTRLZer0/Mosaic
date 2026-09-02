/*
 * Mosaic — account provider infrastructure.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: provider-neutral account state, credentials and connection lifecycle.
 * Changelog:
 * - 2026-08-28: remove concrete provider identity from the account core.
 * - 2026-08-28: expose provider metadata/capabilities and a generic registry.
 * - 2026-08-28: initial provider architecture.
 */
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSNotificationName const MOSAICAccountStateDidChangeNotification;

typedef NS_OPTIONS(NSUInteger, MOSAICAccountProviderCapability) {
    MOSAICAccountProviderCapabilityIdentity = 1UL << 0,
    MOSAICAccountProviderCapabilityMembership = 1UL << 1,
    MOSAICAccountProviderCapabilityEntitlements = 1UL << 2,
    MOSAICAccountProviderCapabilityProfileSync = 1UL << 3,
};

typedef NS_ENUM(NSInteger, MOSAICAccountConnectionState) {
    MOSAICAccountConnectionStateDisconnected = 0,
    MOSAICAccountConnectionStateConnecting,
    MOSAICAccountConnectionStateConnected,
    MOSAICAccountConnectionStateError,
};

@interface MOSAICAccountProviderDescriptor : NSObject <NSCopying>
@property(nonatomic, copy) NSString* identifier;
@property(nonatomic, copy) NSString* displayName;
@property(nonatomic, copy) NSString* systemImageName;
@property(nonatomic, copy) NSString* summary;
@property(nonatomic, assign) MOSAICAccountProviderCapability capabilities;
@property(nonatomic, assign, getter=isConfigurationReady) BOOL configurationReady;
@property(nonatomic, assign) NSInteger sortPriority;
@end

@interface MOSAICAccountSnapshot : NSObject <NSCopying>
@property(nonatomic, copy) NSString* providerIdentifier;
@property(nonatomic, copy) NSString* providerDisplayName;
@property(nonatomic, assign) MOSAICAccountConnectionState state;
@property(nonatomic, assign) BOOL configurationReady;
@property(nonatomic, copy, nullable) NSString* externalUserID;
@property(nonatomic, copy, nullable) NSString* displayName;
@property(nonatomic, copy, nullable) NSString* avatarURLString;
@property(nonatomic, strong, nullable) NSDate* lastSyncAt;
@property(nonatomic, copy) NSDictionary<NSString*, id>* attributes;
@property(nonatomic, copy, nullable) NSString* lastError;
@end

@protocol MOSAICAccountCredentialStore <NSObject>
- (nullable NSData*)credentialDataForProvider:(NSString*)providerIdentifier
                                          key:(NSString*)key
                                        error:(NSError* _Nullable * _Nullable)error;
- (BOOL)setCredentialData:(NSData*)data
              forProvider:(NSString*)providerIdentifier
                      key:(NSString*)key
                    error:(NSError* _Nullable * _Nullable)error;
- (BOOL)removeCredentialsForProvider:(NSString*)providerIdentifier
                               error:(NSError* _Nullable * _Nullable)error;
@end

@protocol MOSAICAccountProviderAdapter <NSObject>
@property(nonatomic, readonly, copy) MOSAICAccountProviderDescriptor* descriptor;

- (void)connectFromPresenter:(UIViewController*)presenter
             credentialStore:(id<MOSAICAccountCredentialStore>)credentialStore
                  completion:(void (^)(MOSAICAccountSnapshot* _Nullable snapshot,
                                       NSError* _Nullable error))completion;

- (void)disconnectWithCredentialStore:(id<MOSAICAccountCredentialStore>)credentialStore
                            completion:(void (^)(NSError* _Nullable error))completion;
@end

/// Thread-safe authority for external accounts. The core intentionally has no
/// knowledge of concrete services; provider packs register adapters at startup.
@interface MOSAICAccountService : NSObject

+ (instancetype)sharedService;

@property(nonatomic, readonly) NSArray<MOSAICAccountProviderDescriptor*>* providerDescriptors;

- (nullable MOSAICAccountSnapshot*)snapshotForProvider:(NSString*)providerIdentifier;
- (nullable MOSAICAccountProviderDescriptor*)descriptorForProvider:(NSString*)providerIdentifier;
- (nullable id<MOSAICAccountProviderAdapter>)adapterForProvider:(NSString*)providerIdentifier;

- (void)registerAdapter:(id<MOSAICAccountProviderAdapter>)adapter;

- (void)connectProvider:(NSString*)providerIdentifier
          fromPresenter:(UIViewController*)presenter
             completion:(void (^_Nullable)(MOSAICAccountSnapshot* _Nullable snapshot,
                                            NSError* _Nullable error))completion;
- (void)disconnectProvider:(NSString*)providerIdentifier
                completion:(void (^_Nullable)(NSError* _Nullable error))completion;

@end

NS_ASSUME_NONNULL_END
