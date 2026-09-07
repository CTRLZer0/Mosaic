/*
 * Mosaic — interactive sandbox permission model.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, MOSAICSandboxEnforcementMode) {
    MOSAICSandboxEnforcementModeDisabled = 0,
    MOSAICSandboxEnforcementModeAudit,
    MOSAICSandboxEnforcementModeCompatible,
    MOSAICSandboxEnforcementModeStrict,
};

typedef NS_ENUM(NSInteger, MOSAICSandboxViolationAction) {
    MOSAICSandboxViolationActionAsk = 0,
    MOSAICSandboxViolationActionDeny,
    MOSAICSandboxViolationActionAllowAndAudit,
};

typedef NS_ENUM(NSInteger, MOSAICSandboxRiskLevel) {
    MOSAICSandboxRiskLevelLow = 0,
    MOSAICSandboxRiskLevelMedium,
    MOSAICSandboxRiskLevelHigh,
    MOSAICSandboxRiskLevelCritical,
};

typedef NS_ENUM(NSInteger, MOSAICSandboxResourceScope) {
    MOSAICSandboxResourceScopeExact = 0,
    MOSAICSandboxResourceScopeSubtree,
};

@interface MOSAICSandboxPermissionRule : NSObject
@property(nonatomic, copy) NSString* operation;
@property(nonatomic, copy) NSString* resource;
@property(nonatomic, assign) BOOL allowed;
@property(nonatomic, assign) MOSAICSandboxRiskLevel risk;
@property(nonatomic, assign) MOSAICSandboxResourceScope resourceScope;
@property(nonatomic, strong) NSDate* createdAt;
@end

@interface MOSAICSandboxPermissionStore : NSObject
+ (instancetype)sharedStore;

@property(nonatomic, assign) MOSAICSandboxEnforcementMode globalMode;
@property(nonatomic, assign) MOSAICSandboxViolationAction violationAction;

- (MOSAICSandboxEnforcementMode)effectiveModeForBundleIdentifier:(NSString*)bundleIdentifier;
- (nullable NSNumber*)modeOverrideForBundleIdentifier:(NSString*)bundleIdentifier;
- (void)setModeOverride:(nullable NSNumber*)mode
     forBundleIdentifier:(NSString*)bundleIdentifier;

- (NSArray<MOSAICSandboxPermissionRule*>*)persistentRulesForBundleIdentifier:(NSString*)bundleIdentifier;
- (nullable MOSAICSandboxPermissionRule*)matchingPersistentRuleForBundleIdentifier:(NSString*)bundleIdentifier
                                                                          operation:(NSString*)operation
                                                                           resource:(NSString*)resource;

- (void)setPersistentDecision:(BOOL)allowed
                    operation:(NSString*)operation
                     resource:(NSString*)resource
                resourceScope:(MOSAICSandboxResourceScope)resourceScope
                         risk:(MOSAICSandboxRiskLevel)risk
          forBundleIdentifier:(NSString*)bundleIdentifier;
- (void)removePersistentRuleAtIndex:(NSUInteger)index
                bundleIdentifier:(NSString*)bundleIdentifier;
- (void)removeAllPersistentRulesForBundleIdentifier:(NSString*)bundleIdentifier;
@end

FOUNDATION_EXPORT NSString* MOSAICSandboxModeName(MOSAICSandboxEnforcementMode mode);
FOUNDATION_EXPORT NSString* MOSAICSandboxViolationActionName(MOSAICSandboxViolationAction action);
FOUNDATION_EXPORT NSString* MOSAICSandboxRiskName(MOSAICSandboxRiskLevel risk);
FOUNDATION_EXPORT NSString* MOSAICSandboxResourceScopeName(MOSAICSandboxResourceScope scope);
FOUNDATION_EXPORT MOSAICSandboxRiskLevel MOSAICSandboxRiskForRequest(NSDictionary* request);
FOUNDATION_EXPORT NSString* MOSAICSandboxHumanExplanationForRequest(NSDictionary* request);

NS_ASSUME_NONNULL_END
