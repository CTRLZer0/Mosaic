/*
 * Mosaic — host-side interactive sandbox permission broker.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicSandboxPermissionBroker.h"
#import "MosaicControlPlaneIO.h"
#import "MosaicSandboxPermissions.h"
#import "MosaicVirtualFileSystem.h"

#import <UIKit/UIKit.h>

@interface MOSAICSandboxPermissionBroker ()
@property(nonatomic, strong) NSMutableSet<NSString*>* pendingRequestIDs;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSMutableArray<NSDictionary*>*>* sessionRules;
@property(nonatomic, strong) dispatch_queue_t stateQueue;
@property(nonatomic, copy, nullable) NSString* activePromptKey;
@property(nonatomic, weak, nullable) UIAlertController* activePromptController;
- (BOOL)beginInteractivePromptForRequest:(NSDictionary*)request;
- (void)finishInteractivePromptForRequest:(NSDictionary*)request;
@end

@implementation MOSAICSandboxPermissionBroker

+ (instancetype)sharedBroker {
    static MOSAICSandboxPermissionBroker* broker;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ broker = [[self alloc] initPrivate]; });
    return broker;
}

- (instancetype)initPrivate {
    self = [super init];
    if (self) {
        _pendingRequestIDs = [NSMutableSet set];
        _sessionRules = [NSMutableDictionary dictionary];
        _stateQueue = dispatch_queue_create("dev.mosaic.sandbox.permission-broker", DISPATCH_QUEUE_SERIAL);
    }
    return self;
}

- (NSString*)pendingKeyForRequest:(NSDictionary*)request {
    return [NSString stringWithFormat:@"%@/%@",
        request[@"transportID"] ?: @"unknown", request[@"requestID"] ?: @"unknown"];
}

- (BOOL)beginInteractivePromptForRequest:(NSDictionary*)request {
    NSString* pendingKey = [self pendingKeyForRequest:request];
    __block BOOL accepted = NO;
    dispatch_sync(self.stateQueue, ^{
        if (self.activePromptKey == nil && ![self.pendingRequestIDs containsObject:pendingKey]) {
            self.activePromptKey = pendingKey;
            [self.pendingRequestIDs addObject:pendingKey];
            accepted = YES;
        }
    });
    return accepted;
}

- (void)finishInteractivePromptForRequest:(NSDictionary*)request {
    NSString* pendingKey = [self pendingKeyForRequest:request];
    dispatch_async(self.stateQueue, ^{
        [self.pendingRequestIDs removeObject:pendingKey];
        if ([self.activePromptKey isEqualToString:pendingKey]) {
            self.activePromptKey = nil;
            self.activePromptController = nil;
        }
    });
}

- (BOOL)requestIsStillLive:(NSDictionary*)request directory:(NSURL*)directory {
    NSString* requestID = request[@"requestID"];
    if (requestID.length == 0 || directory == nil) return NO;
    NSURL* requestURL = [directory URLByAppendingPathComponent:
        [NSString stringWithFormat:@"permission.%@.request", requestID]];
    NSURL* responseURL = [self responseURLForRequest:request directory:directory];
    return [NSFileManager.defaultManager fileExistsAtPath:requestURL.path] &&
           ![NSFileManager.defaultManager fileExistsAtPath:responseURL.path];
}

- (nullable NSString*)decodeHex:(NSString*)hex {
    if (hex.length == 0 || (hex.length % 2) != 0 || hex.length > 8192) return nil;
    NSMutableData* data = [NSMutableData dataWithCapacity:hex.length / 2];
    for (NSUInteger index = 0; index < hex.length; index += 2) {
        unsigned value = 0;
        NSString* byteString = [hex substringWithRange:NSMakeRange(index, 2)];
        NSScanner* scanner = [NSScanner scannerWithString:byteString];
        if (![scanner scanHexInt:&value] || !scanner.isAtEnd) return nil;
        uint8_t byte = (uint8_t)value;
        [data appendBytes:&byte length:1];
    }
    return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
}

- (nullable NSDictionary*)parseRequestAtURL:(NSURL*)url {
    if (url == nil || !MOSAICControlFileNameIsSafe(url.lastPathComponent)) return nil;
    NSData* data = MOSAICReadControlData(url.URLByDeletingLastPathComponent,
                                         url.lastPathComponent, 20000);
    if (data.length == 0) return nil;
    NSString* text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (text.length == 0 || text.length > 20000) return nil;
    NSMutableDictionary* fields = [NSMutableDictionary dictionary];
    for (NSString* line in [text componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet]) {
        NSRange equals = [line rangeOfString:@"="];
        if (equals.location == NSNotFound || equals.location == 0) continue;
        fields[[line substringToIndex:equals.location]] =
            [line substringFromIndex:equals.location + 1];
    }
    if (![fields[@"version"] isEqualToString:@"1"]) return nil;
    NSString* requestID = fields[@"request_id"];
    NSString* transportID = fields[@"transport_id"];
    NSString* runnerSlot = fields[@"runner_slot"];
    NSString* runnerGeneration = fields[@"runner_generation"];
    NSString* operation = [fields[@"operation"] lowercaseString];
    NSString* resource = [self decodeHex:fields[@"resource_hex"]];

    if (requestID.length == 0 || requestID.length > 120 || transportID.length == 0 ||
        runnerSlot.length == 0 || runnerGeneration.length == 0 ||
        operation.length == 0 || resource.length == 0 || ![resource hasPrefix:@"/"]) return nil;
    NSCharacterSet* safeID = [NSCharacterSet characterSetWithCharactersInString:
        @"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-"];
    NSCharacterSet* decimal = NSCharacterSet.decimalDigitCharacterSet;
    if ([requestID rangeOfCharacterFromSet:safeID.invertedSet].location != NSNotFound ||
        [transportID rangeOfCharacterFromSet:safeID.invertedSet].location != NSNotFound ||
        [runnerSlot rangeOfCharacterFromSet:decimal.invertedSet].location != NSNotFound ||
        [runnerGeneration rangeOfCharacterFromSet:decimal.invertedSet].location != NSNotFound) return nil;
    NSString* expectedName = [NSString stringWithFormat:@"permission.%@.request", requestID];
    if (![url.lastPathComponent isEqualToString:expectedName]) return nil;
    static NSSet<NSString*>* operations;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        operations = [NSSet setWithArray:@[
            @"read", @"metadata", @"write", @"create", @"mkdir", @"remove",
            @"rename", @"symlink", @"link", @"chmod", @"execute", @"dynamic-load"
        ]];
    });
    if (![operations containsObject:operation]) return nil;
    return @{
        @"requestID": requestID,
        @"transportID": transportID,
        @"runnerSlot": @(strtoull(runnerSlot.UTF8String, NULL, 10)),
        @"runnerGeneration": @(strtoull(runnerGeneration.UTF8String, NULL, 10)),
        @"operation": operation,
        @"resource": resource.stringByStandardizingPath,
        @"pid": fields[@"pid"] ?: @"",
        @"mainThread": @([fields[@"main_thread"] boolValue]),
    };
}

- (NSURL*)responseURLForRequest:(NSDictionary*)request directory:(NSURL*)directory {
    return [directory URLByAppendingPathComponent:[NSString stringWithFormat:
        @"permission.%@.response", request[@"requestID"]]];
}

- (BOOL)resource:(NSString*)resource
        matchesRuleResource:(NSString*)root
                      scope:(MOSAICSandboxResourceScope)scope {
    NSString* requested = resource.stringByStandardizingPath;
    NSString* granted = root.stringByStandardizingPath;
    if ([requested isEqualToString:granted]) return YES;
    if (scope != MOSAICSandboxResourceScopeSubtree || ![requested hasPrefix:granted] ||
        requested.length <= granted.length) return NO;
    return [granted hasSuffix:@"/"] || [requested characterAtIndex:granted.length] == '/';
}

- (MOSAICSandboxResourceScope)resourceScopeForRequest:(NSDictionary*)request {
    NSString* resource = request[@"resource"];
    if (resource.length == 0) return MOSAICSandboxResourceScopeExact;

    // Only resolve paths in Mosaic-owned namespaces through the VFS. Native
    // system paths such as /System must not be accidentally reinterpreted as a
    // similarly named guest VFS directory.
    static NSArray<NSString*>* ownedPrefixes;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        ownedPrefixes = @[@"/Applications", @"/Files", @"/AppData", @"/Shared", @"/Users"];
    });
    NSString* inspectionPath = resource;
    for (NSString* prefix in ownedPrefixes) {
        if ([resource isEqualToString:prefix] || [resource hasPrefix:[prefix stringByAppendingString:@"/"]]) {
            NSURL* backing = [MosaicVirtualFileSystem.sharedFileSystem
                backingURLForVirtualPath:resource error:nil];
            if (backing.path.length > 0) inspectionPath = backing.path;
            break;
        }
    }
    BOOL isDirectory = NO;
    if ([NSFileManager.defaultManager fileExistsAtPath:inspectionPath isDirectory:&isDirectory] &&
        isDirectory) return MOSAICSandboxResourceScopeSubtree;
    return MOSAICSandboxResourceScopeExact;
}

- (nullable NSDictionary*)sessionRuleForRequest:(NSDictionary*)request
                                    transportID:(NSString*)transportID {
    __block NSDictionary* match = nil;
    dispatch_sync(self.stateQueue, ^{
        for (NSDictionary* rule in self.sessionRules[transportID] ?: @[]) {
            if (![rule[@"operation"] isEqualToString:request[@"operation"]]) continue;
            MOSAICSandboxResourceScope scope = [rule[@"resourceScope"] isEqualToString:@"subtree"]
                ? MOSAICSandboxResourceScopeSubtree : MOSAICSandboxResourceScopeExact;
            if ([self resource:request[@"resource"] matchesRuleResource:rule[@"resource"] scope:scope]) {
                match = rule;
                break;
            }
        }
    });
    return match;
}

- (void)addSessionRuleForRequest:(NSDictionary*)request
                     transportID:(NSString*)transportID {
    dispatch_async(self.stateQueue, ^{
        NSMutableArray* rules = self.sessionRules[transportID];
        if (rules == nil) {
            rules = [NSMutableArray array];
            self.sessionRules[transportID] = rules;
        }
        MOSAICSandboxResourceScope scope = [self resourceScopeForRequest:request];
        [rules addObject:@{ @"operation": request[@"operation"],
                            @"resource": request[@"resource"],
                            @"resourceScope": MOSAICSandboxResourceScopeName(scope),
                            @"allowed": @YES }];
    });
}

- (void)writeDecision:(BOOL)allowed
                scope:(NSString*)scope
              request:(NSDictionary*)request
            directory:(NSURL*)directory {
    NSURL* responseURL = [self responseURLForRequest:request directory:directory];
    NSString* responseName = responseURL.lastPathComponent;
    NSString* body = [NSString stringWithFormat:
        @"version=1\nrequest_id=%@\ntransport_id=%@\nrunner_slot=%@\nrunner_generation=%@\n"
         "decision=%@\nscope=%@\n",
        request[@"requestID"], request[@"transportID"], request[@"runnerSlot"],
        request[@"runnerGeneration"], allowed ? @"allow" : @"deny", scope ?: @"once"];
    NSData* bodyData = [body dataUsingEncoding:NSUTF8StringEncoding];
    if (!MOSAICWriteControlData(directory, responseName, bodyData, 2048)) {
        NSLog(@"[MosaicSandboxBroker] cannot publish response %@ securely",
              request[@"requestID"]);
    }
    NSString* pendingKey = [self pendingKeyForRequest:request];
    dispatch_async(self.stateQueue, ^{
        [self.pendingRequestIDs removeObject:pendingKey];
    });
}

- (nullable UIViewController*)topPresenter {
    UIWindow* window = nil;
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if (scene.activationState != UISceneActivationStateForegroundActive ||
            ![scene isKindOfClass:UIWindowScene.class]) continue;
        for (UIWindow* candidate in ((UIWindowScene*)scene).windows) {
            if (candidate.isKeyWindow) { window = candidate; break; }
        }
        if (window != nil) break;
    }
    UIViewController* controller = window.rootViewController;
    while (controller.presentedViewController != nil) controller = controller.presentedViewController;
    if ([controller isKindOfClass:UINavigationController.class])
        controller = ((UINavigationController*)controller).visibleViewController;
    return controller;
}

- (void)persistAllowRequest:(NSDictionary*)request
           bundleIdentifier:(NSString*)bundleIdentifier
                  directory:(NSURL*)directory {
    if (![self requestIsStillLive:request directory:directory]) {
        [self finishInteractivePromptForRequest:request];
        return;
    }
    MOSAICSandboxRiskLevel risk = MOSAICSandboxRiskForRequest(request);
    MOSAICSandboxResourceScope scope = [self resourceScopeForRequest:request];
    [MOSAICSandboxPermissionStore.sharedStore setPersistentDecision:YES
        operation:request[@"operation"] resource:request[@"resource"] resourceScope:scope risk:risk
        forBundleIdentifier:bundleIdentifier];
    [self writeDecision:YES scope:@"persistent" request:request directory:directory];
    [self finishInteractivePromptForRequest:request];
}

- (void)confirmPersistentAllowForRequest:(NSDictionary*)request
                        bundleIdentifier:(NSString*)bundleIdentifier
                               appName:(NSString*)appName
                              directory:(NSURL*)directory
                              presenter:(UIViewController*)presenter {
    MOSAICSandboxRiskLevel risk = MOSAICSandboxRiskForRequest(request);
    if (risk < MOSAICSandboxRiskLevelHigh) {
        [self persistAllowRequest:request bundleIdentifier:bundleIdentifier directory:directory];
        return;
    }
    UIAlertController* confirmation = [UIAlertController
        alertControllerWithTitle:@"Keep this permission?"
        message:[NSString stringWithFormat:
            @"%@ will be allowed to perform this %@-risk action in future sessions without asking again.",
            appName, MOSAICSandboxRiskName(risk)]
        preferredStyle:UIAlertControllerStyleAlert];
    [confirmation addAction:[UIAlertAction actionWithTitle:@"Deny"
        style:UIAlertActionStyleCancel handler:^(__unused UIAlertAction* action) {
        [self writeDecision:NO scope:@"once" request:request directory:directory];
        [self finishInteractivePromptForRequest:request];
    }]];
    [confirmation addAction:[UIAlertAction actionWithTitle:@"Always Allow"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
        [self persistAllowRequest:request bundleIdentifier:bundleIdentifier directory:directory];
    }]];
    [presenter presentViewController:confirmation animated:YES completion:nil];
}

- (void)presentPromptForRequest:(NSDictionary*)request
               bundleIdentifier:(NSString*)bundleIdentifier
                        appName:(NSString*)appName
                       directory:(NSURL*)directory {
    UIViewController* presenter = [self topPresenter];
    if (presenter == nil) {
        [self finishInteractivePromptForRequest:request];
        return;
    }
    MOSAICSandboxRiskLevel risk = MOSAICSandboxRiskForRequest(request);
    NSString* explanation = MOSAICSandboxHumanExplanationForRequest(request);
    NSString* message = [NSString stringWithFormat:
        @"%@\n\nRisk: %@\nOperation: %@",
        explanation, [MOSAICSandboxRiskName(risk) uppercaseString], request[@"operation"]];
    UIAlertController* alert = [UIAlertController
        alertControllerWithTitle:[NSString stringWithFormat:@"%@ requests additional access", appName]
        message:message preferredStyle:UIAlertControllerStyleAlert];
    NSString* pendingKey = [self pendingKeyForRequest:request];
    dispatch_async(self.stateQueue, ^{
        if ([self.activePromptKey isEqualToString:pendingKey]) self.activePromptController = alert;
    });

    [alert addAction:[UIAlertAction actionWithTitle:@"Deny"
        style:UIAlertActionStyleCancel handler:^(__unused UIAlertAction* action) {
        [self writeDecision:NO scope:@"once" request:request directory:directory];
        [self finishInteractivePromptForRequest:request];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Allow Once"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
        [self writeDecision:YES scope:@"once" request:request directory:directory];
        [self finishInteractivePromptForRequest:request];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Allow for Session"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
        if ([self requestIsStillLive:request directory:directory]) {
            [self addSessionRuleForRequest:request transportID:request[@"transportID"]];
            [self writeDecision:YES scope:@"session" request:request directory:directory];
        }
        [self finishInteractivePromptForRequest:request];
    }]];
    [alert addAction:[UIAlertAction actionWithTitle:@"Always Allow"
        style:UIAlertActionStyleDefault handler:^(__unused UIAlertAction* action) {
        dispatch_async(dispatch_get_main_queue(), ^{
            UIViewController* current = [self topPresenter];
            if (current == nil) {
                [self writeDecision:NO scope:@"once" request:request directory:directory];
                [self finishInteractivePromptForRequest:request];
                return;
            }
            [self confirmPersistentAllowForRequest:request bundleIdentifier:bundleIdentifier
                appName:appName directory:directory presenter:current];
        });
    }]];
    [presenter presentViewController:alert animated:YES completion:nil];
}

- (void)processRequestsInDirectory:(NSURL*)directory
                  bundleIdentifier:(NSString*)bundleIdentifier
                   applicationName:(NSString*)applicationName
                       transportID:(NSString*)transportID
                         runnerSlot:(NSUInteger)runnerSlot
                   runnerGeneration:(uint64_t)runnerGeneration {
    if (directory == nil || bundleIdentifier.length == 0 || transportID.length == 0) return;
    NSDirectoryEnumerator<NSURL*>* files = [NSFileManager.defaultManager enumeratorAtURL:directory
        includingPropertiesForKeys:nil
        options:(NSDirectoryEnumerationSkipsHiddenFiles | NSDirectoryEnumerationSkipsSubdirectoryDescendants)
        errorHandler:nil];
    NSUInteger scanned = 0;
    NSUInteger processed = 0;
    for (NSURL* url in files) {
        if (++scanned > 256 || processed >= 64) break;
        if (![url.lastPathComponent hasPrefix:@"permission."] ||
            ![url.pathExtension isEqualToString:@"request"] ||
            !MOSAICControlFileNameIsSafe(url.lastPathComponent)) continue;
        ++processed;
        NSDictionary* request = [self parseRequestAtURL:url];
        if (request == nil) continue;
        if ([NSFileManager.defaultManager fileExistsAtPath:
                [self responseURLForRequest:request directory:directory].path]) continue;
        const BOOL identityMatches = [request[@"transportID"] isEqualToString:transportID] &&
            [request[@"runnerSlot"] unsignedIntegerValue] == runnerSlot &&
            [request[@"runnerGeneration"] unsignedLongLongValue] == runnerGeneration;
        if (!identityMatches) {
            NSLog(@"[MosaicSandboxBroker] rejecting stale/foreign request %@ for %@",
                  request[@"requestID"], transportID);
            [self writeDecision:NO scope:@"invalid-identity" request:request directory:directory];
            continue;
        }

        MOSAICSandboxPermissionStore* store = MOSAICSandboxPermissionStore.sharedStore;
        MOSAICSandboxEnforcementMode mode = [store effectiveModeForBundleIdentifier:bundleIdentifier];
        if (mode == MOSAICSandboxEnforcementModeDisabled || mode == MOSAICSandboxEnforcementModeAudit) {
            [self writeDecision:YES scope:@"once" request:request directory:directory];
            continue;
        }
        MOSAICSandboxPermissionRule* persistent = [store
            matchingPersistentRuleForBundleIdentifier:bundleIdentifier
            operation:request[@"operation"] resource:request[@"resource"]];
        if (persistent != nil) {
            [self writeDecision:persistent.allowed scope:@"persistent" request:request directory:directory];
            continue;
        }
        NSDictionary* session = [self sessionRuleForRequest:request transportID:transportID];
        if (session != nil) {
            [self writeDecision:[session[@"allowed"] boolValue] scope:@"session"
                       request:request directory:directory];
            continue;
        }
        MOSAICSandboxViolationAction action = store.violationAction;
        if (action == MOSAICSandboxViolationActionDeny) {
            [self writeDecision:NO scope:@"once" request:request directory:directory];
            continue;
        }
        if (action == MOSAICSandboxViolationActionAllowAndAudit) {
            NSLog(@"[MosaicSandboxBroker] audit allow %@ %@ for %@",
                  request[@"operation"], request[@"resource"], bundleIdentifier);
            [self writeDecision:YES scope:@"once" request:request directory:directory];
            continue;
        }
        if (![self beginInteractivePromptForRequest:request]) continue;
        dispatch_async(dispatch_get_main_queue(), ^{
            [self presentPromptForRequest:request bundleIdentifier:bundleIdentifier
                appName:applicationName.length > 0 ? applicationName : bundleIdentifier
                directory:directory];
        });
        break; // one interactive prompt at a time; later requests stay parked.
    }
}

- (void)clearSessionPermissionsForTransportID:(NSString*)transportID {
    if (transportID.length == 0) return;
    dispatch_async(self.stateQueue, ^{
        [self.sessionRules removeObjectForKey:transportID];
        NSString* prefix = [transportID stringByAppendingString:@"/"];
        NSSet<NSString*>* matches = [self.pendingRequestIDs objectsPassingTest:
            ^BOOL(NSString* key, BOOL* stop) {
                (void)stop; return [key hasPrefix:prefix];
            }];
        if (matches.count > 0) [self.pendingRequestIDs minusSet:matches];
        if ([self.activePromptKey hasPrefix:prefix]) {
            UIAlertController* stalePrompt = self.activePromptController;
            self.activePromptKey = nil;
            self.activePromptController = nil;
            if (stalePrompt != nil) {
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (stalePrompt.presentingViewController != nil) {
                        [stalePrompt dismissViewControllerAnimated:YES completion:nil];
                    }
                });
            }
        }
    });
}

@end
