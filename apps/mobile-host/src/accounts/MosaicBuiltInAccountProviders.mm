/*
 * Mosaic — built-in account providers.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Mosaic-shipped provider adapters registered into the generic account core.
 * Changelog:
 * - 2026-08-28: add Patreon as the first optional built-in provider placeholder.
 */
#import "MosaicBuiltInAccountProviders.h"

#import "MosaicAccountService.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

@interface MOSAICPatreonAccountProvider : NSObject <MOSAICAccountProviderAdapter>
@property(nonatomic, copy) MOSAICAccountProviderDescriptor* descriptor;
@end

@implementation MOSAICPatreonAccountProvider

- (instancetype)init {
    self = [super init];
    if (!self) return nil;

    MOSAICAccountProviderDescriptor* descriptor = [[MOSAICAccountProviderDescriptor alloc] init];
    descriptor.identifier = @"patreon";
    descriptor.displayName = @"Patreon";
    descriptor.systemImageName = @"person.2.badge.gearshape.fill";
    descriptor.summary = @"Membership e vantaggi collegati al progetto.";
    descriptor.capabilities = MOSAICAccountProviderCapabilityIdentity |
                              MOSAICAccountProviderCapabilityMembership |
                              MOSAICAccountProviderCapabilityEntitlements;
    descriptor.configurationReady = NO;
    descriptor.sortPriority = 10;
    _descriptor = descriptor;
    return self;
}

- (void)connectFromPresenter:(UIViewController*)presenter
             credentialStore:(id<MOSAICAccountCredentialStore>)credentialStore
                  completion:(void (^)(MOSAICAccountSnapshot* _Nullable,
                                       NSError* _Nullable))completion {
    (void)presenter;
    (void)credentialStore;
    NSError* error = [NSError errorWithDomain:@"dev.mosaic.account.provider"
                                         code:1
                                     userInfo:@{
        NSLocalizedDescriptionKey : MOSAICL(@"account.providers.this_provider_is_not_yet_configured_for_authenti")
    }];
    completion(nil, error);
}

- (void)disconnectWithCredentialStore:(id<MOSAICAccountCredentialStore>)credentialStore
                            completion:(void (^)(NSError* _Nullable))completion {
    NSError* error = nil;
    [credentialStore removeCredentialsForProvider:self.descriptor.identifier error:&error];
    completion(error);
}

@end

void MOSAICRegisterBuiltInAccountProviders(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        MOSAICAccountService* service = MOSAICAccountService.sharedService;
        [service registerAdapter:[[MOSAICPatreonAccountProvider alloc] init]];
    });
}

NS_ASSUME_NONNULL_END
