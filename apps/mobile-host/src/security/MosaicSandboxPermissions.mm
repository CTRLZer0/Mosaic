/*
 * Mosaic — interactive sandbox permission persistence and risk model.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicSandboxPermissions.h"

static NSString* const kMOSAICSandboxGlobalModeKey = @"MOSAICSandbox.GlobalMode.v1";
static NSString* const kMOSAICSandboxViolationActionKey = @"MOSAICSandbox.ViolationAction.v1";
static NSString* const kMOSAICSandboxAppModesKey = @"MOSAICSandbox.AppModes.v1";
static NSString* const kMOSAICSandboxRulesKey = @"MOSAICSandbox.PersistentRules.v1";

@implementation MOSAICSandboxPermissionRule
@end

static NSString* MOSAICNormalizedResource(NSString* resource) {
    if (resource.length == 0) return @"/";
    NSString* standardized = resource.stringByStandardizingPath;
    if (standardized.length == 0) return resource;
    if ([standardized hasPrefix:@"/private/var/"]) {
        return [standardized substringFromIndex:@"/private".length];
    }
    return standardized;
}

static BOOL MOSAICResourceMatches(NSString* requested, NSString* granted,
                                  MOSAICSandboxResourceScope scope) {
    requested = MOSAICNormalizedResource(requested);
    granted = MOSAICNormalizedResource(granted);
    if ([requested isEqualToString:granted]) return YES;
    if (scope != MOSAICSandboxResourceScopeSubtree || ![requested hasPrefix:granted] ||
        requested.length <= granted.length) return NO;
    return [granted hasSuffix:@"/"] || [requested characterAtIndex:granted.length] == '/';
}

@implementation MOSAICSandboxPermissionStore

+ (instancetype)sharedStore {
    static MOSAICSandboxPermissionStore* store;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ store = [[self alloc] init]; });
    return store;
}

- (MOSAICSandboxEnforcementMode)globalMode {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    if ([defaults objectForKey:kMOSAICSandboxGlobalModeKey] == nil) {
        return MOSAICSandboxEnforcementModeDisabled;
    }
    NSInteger value = [defaults integerForKey:kMOSAICSandboxGlobalModeKey];
    return (value >= MOSAICSandboxEnforcementModeDisabled &&
            value <= MOSAICSandboxEnforcementModeStrict)
        ? (MOSAICSandboxEnforcementMode)value : MOSAICSandboxEnforcementModeDisabled;
}

- (void)setGlobalMode:(MOSAICSandboxEnforcementMode)mode {
    [NSUserDefaults.standardUserDefaults setInteger:mode forKey:kMOSAICSandboxGlobalModeKey];
}

- (MOSAICSandboxViolationAction)violationAction {
    NSUserDefaults* defaults = NSUserDefaults.standardUserDefaults;
    if ([defaults objectForKey:kMOSAICSandboxViolationActionKey] == nil) {
        return MOSAICSandboxViolationActionAsk;
    }
    NSInteger value = [defaults integerForKey:kMOSAICSandboxViolationActionKey];
    return (value >= MOSAICSandboxViolationActionAsk &&
            value <= MOSAICSandboxViolationActionAllowAndAudit)
        ? (MOSAICSandboxViolationAction)value : MOSAICSandboxViolationActionAsk;
}

- (void)setViolationAction:(MOSAICSandboxViolationAction)action {
    [NSUserDefaults.standardUserDefaults setInteger:action
                                             forKey:kMOSAICSandboxViolationActionKey];
}

- (NSDictionary*)appModes {
    NSDictionary* value = [NSUserDefaults.standardUserDefaults
        dictionaryForKey:kMOSAICSandboxAppModesKey];
    return value ?: @{};
}

- (nullable NSNumber*)modeOverrideForBundleIdentifier:(NSString*)bundleIdentifier {
    if (bundleIdentifier.length == 0) return nil;
    id value = [self appModes][bundleIdentifier];
    return [value isKindOfClass:NSNumber.class] ? value : nil;
}

- (void)setModeOverride:(nullable NSNumber*)mode
     forBundleIdentifier:(NSString*)bundleIdentifier {
    if (bundleIdentifier.length == 0) return;
    NSMutableDictionary* values = [[self appModes] mutableCopy];
    if (mode == nil) [values removeObjectForKey:bundleIdentifier];
    else values[bundleIdentifier] = mode;
    [NSUserDefaults.standardUserDefaults setObject:values forKey:kMOSAICSandboxAppModesKey];
}

- (MOSAICSandboxEnforcementMode)effectiveModeForBundleIdentifier:(NSString*)bundleIdentifier {
    NSNumber* override = [self modeOverrideForBundleIdentifier:bundleIdentifier];
    if (override == nil) return self.globalMode;
    NSInteger value = override.integerValue;
    return (value >= MOSAICSandboxEnforcementModeDisabled &&
            value <= MOSAICSandboxEnforcementModeStrict)
        ? (MOSAICSandboxEnforcementMode)value : self.globalMode;
}

- (NSDictionary*)allRuleDictionaries {
    NSDictionary* value = [NSUserDefaults.standardUserDefaults
        dictionaryForKey:kMOSAICSandboxRulesKey];
    return value ?: @{};
}

- (NSArray<NSDictionary*>*)ruleDictionariesForBundleIdentifier:(NSString*)bundleIdentifier {
    id value = [self allRuleDictionaries][bundleIdentifier];
    return [value isKindOfClass:NSArray.class] ? value : @[];
}

- (NSArray<MOSAICSandboxPermissionRule*>*)persistentRulesForBundleIdentifier:(NSString*)bundleIdentifier {
    NSMutableArray* result = [NSMutableArray array];
    for (NSDictionary* dictionary in [self ruleDictionariesForBundleIdentifier:bundleIdentifier]) {
        if (![dictionary isKindOfClass:NSDictionary.class]) continue;
        NSString* operation = [dictionary[@"operation"] isKindOfClass:NSString.class]
            ? dictionary[@"operation"] : nil;
        NSString* resource = [dictionary[@"resource"] isKindOfClass:NSString.class]
            ? dictionary[@"resource"] : nil;
        if (operation.length == 0 || resource.length == 0) continue;
        MOSAICSandboxPermissionRule* rule = [[MOSAICSandboxPermissionRule alloc] init];
        rule.operation = operation;
        rule.resource = resource;
        rule.allowed = [dictionary[@"allowed"] boolValue];
        rule.risk = (MOSAICSandboxRiskLevel)[dictionary[@"risk"] integerValue];
        // Legacy v1 rules had prefix semantics implicitly. Treating them as exact
        // on migration is deliberately fail-closed: a historical grant to one file
        // must not silently become authority over a future directory at that path.
        NSString* scope = [dictionary[@"resourceScope"] isKindOfClass:NSString.class]
            ? dictionary[@"resourceScope"] : @"exact";
        rule.resourceScope = [scope isEqualToString:@"subtree"]
            ? MOSAICSandboxResourceScopeSubtree : MOSAICSandboxResourceScopeExact;
        NSTimeInterval timestamp = [dictionary[@"createdAt"] doubleValue];
        rule.createdAt = timestamp > 0 ? [NSDate dateWithTimeIntervalSince1970:timestamp] : [NSDate date];
        [result addObject:rule];
    }
    return result;
}

- (nullable MOSAICSandboxPermissionRule*)matchingPersistentRuleForBundleIdentifier:(NSString*)bundleIdentifier
                                                                          operation:(NSString*)operation
                                                                           resource:(NSString*)resource {
    for (MOSAICSandboxPermissionRule* rule in [self persistentRulesForBundleIdentifier:bundleIdentifier]) {
        if ([rule.operation isEqualToString:operation] &&
            MOSAICResourceMatches(resource, rule.resource, rule.resourceScope)) return rule;
    }
    return nil;
}

- (void)setPersistentDecision:(BOOL)allowed
                    operation:(NSString*)operation
                     resource:(NSString*)resource
                resourceScope:(MOSAICSandboxResourceScope)resourceScope
                         risk:(MOSAICSandboxRiskLevel)risk
          forBundleIdentifier:(NSString*)bundleIdentifier {
    if (bundleIdentifier.length == 0 || operation.length == 0 || resource.length == 0) return;
    NSMutableDictionary* all = [[self allRuleDictionaries] mutableCopy];
    NSMutableArray* rules = [[self ruleDictionariesForBundleIdentifier:bundleIdentifier] mutableCopy];
    NSString* normalized = MOSAICNormalizedResource(resource);
    NSIndexSet* duplicates = [rules indexesOfObjectsPassingTest:^BOOL(NSDictionary* object, NSUInteger idx, BOOL* stop) {
        (void)idx; (void)stop;
        NSString* existingScope = [object[@"resourceScope"] isKindOfClass:NSString.class]
            ? object[@"resourceScope"] : @"exact";
        return [object[@"operation"] isEqualToString:operation] &&
               [existingScope isEqualToString:MOSAICSandboxResourceScopeName(resourceScope)] &&
               [MOSAICNormalizedResource(object[@"resource"] ?: @"") isEqualToString:normalized];
    }];
    if (duplicates.count > 0) [rules removeObjectsAtIndexes:duplicates];
    [rules addObject:@{
        @"operation": operation,
        @"resource": normalized,
        @"allowed": @(allowed),
        @"risk": @(risk),
        @"resourceScope": MOSAICSandboxResourceScopeName(resourceScope),
        @"createdAt": @([NSDate date].timeIntervalSince1970),
    }];
    all[bundleIdentifier] = rules;
    [NSUserDefaults.standardUserDefaults setObject:all forKey:kMOSAICSandboxRulesKey];
}

- (void)removePersistentRuleAtIndex:(NSUInteger)index
                bundleIdentifier:(NSString*)bundleIdentifier {
    if (bundleIdentifier.length == 0) return;
    NSMutableDictionary* all = [[self allRuleDictionaries] mutableCopy];
    NSMutableArray* rules = [[self ruleDictionariesForBundleIdentifier:bundleIdentifier] mutableCopy];
    if (index >= rules.count) return;
    [rules removeObjectAtIndex:index];
    if (rules.count == 0) [all removeObjectForKey:bundleIdentifier];
    else all[bundleIdentifier] = rules;
    [NSUserDefaults.standardUserDefaults setObject:all forKey:kMOSAICSandboxRulesKey];
}

- (void)removeAllPersistentRulesForBundleIdentifier:(NSString*)bundleIdentifier {
    if (bundleIdentifier.length == 0) return;
    NSMutableDictionary* all = [[self allRuleDictionaries] mutableCopy];
    [all removeObjectForKey:bundleIdentifier];
    [NSUserDefaults.standardUserDefaults setObject:all forKey:kMOSAICSandboxRulesKey];
}

@end

NSString* MOSAICSandboxModeName(MOSAICSandboxEnforcementMode mode) {
    switch (mode) {
        case MOSAICSandboxEnforcementModeDisabled: return @"disabled";
        case MOSAICSandboxEnforcementModeAudit: return @"audit";
        case MOSAICSandboxEnforcementModeCompatible: return @"compatible";
        case MOSAICSandboxEnforcementModeStrict: return @"strict";
    }
    return @"disabled";
}

NSString* MOSAICSandboxViolationActionName(MOSAICSandboxViolationAction action) {
    switch (action) {
        case MOSAICSandboxViolationActionAsk: return @"ask";
        case MOSAICSandboxViolationActionDeny: return @"deny";
        case MOSAICSandboxViolationActionAllowAndAudit: return @"allow-audit";
    }
    return @"ask";
}

NSString* MOSAICSandboxRiskName(MOSAICSandboxRiskLevel risk) {
    switch (risk) {
        case MOSAICSandboxRiskLevelLow: return @"low";
        case MOSAICSandboxRiskLevelMedium: return @"medium";
        case MOSAICSandboxRiskLevelHigh: return @"high";
        case MOSAICSandboxRiskLevelCritical: return @"critical";
    }
    return @"medium";
}

NSString* MOSAICSandboxResourceScopeName(MOSAICSandboxResourceScope scope) {
    return scope == MOSAICSandboxResourceScopeSubtree ? @"subtree" : @"exact";
}

static BOOL MOSAICSensitiveSystemResource(NSString* resource) {
    NSString* path = MOSAICNormalizedResource(resource ?: @"");
    return [path isEqualToString:@"/System"] || [path hasPrefix:@"/System/"] ||
           [path isEqualToString:@"/Library"] || [path hasPrefix:@"/Library/"] ||
           [path isEqualToString:@"/usr"] || [path hasPrefix:@"/usr/"] ||
           [path isEqualToString:@"/etc"] || [path hasPrefix:@"/etc/"];
}

MOSAICSandboxRiskLevel MOSAICSandboxRiskForRequest(NSDictionary* request) {
    NSString* operation = [request[@"operation"] isKindOfClass:NSString.class]
        ? [request[@"operation"] lowercaseString] : @"";
    NSString* resource = [request[@"resource"] isKindOfClass:NSString.class]
        ? request[@"resource"] : @"";

    if ([operation isEqualToString:@"execute"] ||
        [operation isEqualToString:@"dynamic-load"]) {
        return MOSAICSandboxRiskLevelCritical;
    }
    if ([operation isEqualToString:@"remove"] ||
        [operation isEqualToString:@"rename"] ||
        [operation isEqualToString:@"symlink"] ||
        [operation isEqualToString:@"link"]) {
        return MOSAICSandboxRiskLevelHigh;
    }
    if ([operation isEqualToString:@"write"] ||
        [operation isEqualToString:@"create"] ||
        [operation isEqualToString:@"mkdir"] ||
        [operation isEqualToString:@"chmod"]) {
        return MOSAICSensitiveSystemResource(resource)
            ? MOSAICSandboxRiskLevelHigh : MOSAICSandboxRiskLevelMedium;
    }
    if (MOSAICSensitiveSystemResource(resource)) return MOSAICSandboxRiskLevelMedium;
    return MOSAICSandboxRiskLevelLow;
}

NSString* MOSAICSandboxHumanExplanationForRequest(NSDictionary* request) {
    NSString* operation = [request[@"operation"] isKindOfClass:NSString.class]
        ? [request[@"operation"] lowercaseString] : @"access";
    NSString* resource = [request[@"resource"] isKindOfClass:NSString.class]
        ? MOSAICNormalizedResource(request[@"resource"]) : @"unknown resource";
    NSDictionary<NSString*, NSString*>* verbs = @{
        @"read": @"read data from",
        @"metadata": @"inspect information about",
        @"write": @"modify",
        @"create": @"create a file or directory in",
        @"mkdir": @"create a directory in",
        @"remove": @"delete",
        @"rename": @"rename or move",
        @"symlink": @"create a symbolic link involving",
        @"link": @"create a hard link involving",
        @"execute": @"execute code from",
        @"dynamic-load": @"load executable code from",
        @"chmod": @"change permissions on",
    };
    NSString* verb = verbs[operation] ?: @"access";
    return [NSString stringWithFormat:@"The application wants to %@ %@.", verb, resource];
}
