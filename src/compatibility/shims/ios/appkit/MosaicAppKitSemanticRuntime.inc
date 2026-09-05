/*
 * Mosaic — AppKit semantic dispatch runtime
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: executes trust-gated Objective-C semantic contracts and keeps
 * per-object compatibility state without treating ABI discovery as behavior.
 * Changelog:
 * - 2026-08-30 — keep external semantic caches non-executable outside explicit diagnostics.
 * - 2026-08-30 — add built-in state-pair registration and host-object binding.
 * - 2026-08-30 — initial trust-gated contract cache, state store and forwarding.
 */

#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef NS_ENUM(NSUInteger, MOSAICSemanticRuntimeStrategy) {
    MOSAICSemanticRuntimeStrategyUnsupported = 0,
    MOSAICSemanticRuntimeStrategyNativeExact,
    MOSAICSemanticRuntimeStrategyNativeRenamed,
    MOSAICSemanticRuntimeStrategyStateGet,
    MOSAICSemanticRuntimeStrategyStateSet,
};

typedef NS_ENUM(NSUInteger, MOSAICSemanticRuntimeTrust) {
    MOSAICSemanticRuntimeTrustABIOnly = 0,
    MOSAICSemanticRuntimeTrustObserved,
    MOSAICSemanticRuntimeTrustHostExact,
    MOSAICSemanticRuntimeTrustDifferentiallyVerified,
    MOSAICSemanticRuntimeTrustBuiltIn,
};

@interface MOSAICSemanticRuntimeContract : NSObject
@property(nonatomic, copy) NSString* className;
@property(nonatomic, copy) NSString* selectorName;
@property(nonatomic, copy) NSString* abiEncoding;
@property(nonatomic, copy) NSString* hostClassName;
@property(nonatomic, copy) NSString* hostSelectorName;
@property(nonatomic, assign) BOOL classMethod;
@property(nonatomic, assign) MOSAICSemanticRuntimeStrategy strategy;
@property(nonatomic, assign) MOSAICSemanticRuntimeTrust trust;
@property(nonatomic, assign) NSUInteger stateSlot;
@property(nonatomic, assign) NSUInteger argumentIndex;
@end

@implementation MOSAICSemanticRuntimeContract
@end

@interface MOSAICSemanticStateBox : NSObject
@property(nonatomic, strong) NSMutableDictionary<NSNumber*, id>* values;
@property(nonatomic, strong) NSObject* lock;
@end

@implementation MOSAICSemanticStateBox
- (instancetype)init {
    self = [super init];
    if (self != nil) {
        _values = [NSMutableDictionary dictionary];
        _lock = [[NSObject alloc] init];
    }
    return self;
}
@end

static char MOSAICSemanticStateKey;
static char MOSAICSemanticHostObjectKey;
static NSString* const kMOSAICSemanticCatalogHeader = @"MOSAIC-OBJC-SEMANTIC\t1";
static NSString* const kMOSAICSemanticCatalogFileName = @"objc-semantic.mosaicsem";
static const NSUInteger kMOSAICSemanticCatalogMaxBytes = 4 * 1024 * 1024;
static const NSUInteger kMOSAICSemanticCatalogMaxRecords = 16384;
static const NSUInteger kMOSAICSemanticFieldMaxBytes = 4096;

static NSMutableDictionary<NSString*, MOSAICSemanticRuntimeContract*>*
MOSAICSemanticInstanceContracts(void) {
    static NSMutableDictionary<NSString*, MOSAICSemanticRuntimeContract*>* values;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ values = [NSMutableDictionary dictionary]; });
    return values;
}

static NSMutableDictionary<NSString*, MOSAICSemanticRuntimeContract*>*
MOSAICSemanticClassContracts(void) {
    static NSMutableDictionary<NSString*, MOSAICSemanticRuntimeContract*>* values;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ values = [NSMutableDictionary dictionary]; });
    return values;
}

static NSObject* MOSAICSemanticRegistryLock(void) {
    static NSObject* lock;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ lock = [[NSObject alloc] init]; });
    return lock;
}

static NSMutableSet<NSString*>* MOSAICSemanticExecutedContracts(void) {
    static NSMutableSet<NSString*>* values;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ values = [NSMutableSet set]; });
    return values;
}

static BOOL MOSAICSemanticInitializationTraceEnabled(void) {
    const char* value = getenv("MOSAIC_INITIALIZATION_TRACE");
    return value != NULL && value[0] != '\0' && strcmp(value, "0") != 0 &&
           strcmp(value, "false") != 0 && strcmp(value, "off") != 0;
}

static const char* MOSAICSemanticRuntimeStrategyName(MOSAICSemanticRuntimeStrategy strategy) {
    switch (strategy) {
        case MOSAICSemanticRuntimeStrategyNativeExact: return "native-exact";
        case MOSAICSemanticRuntimeStrategyNativeRenamed: return "native-renamed";
        case MOSAICSemanticRuntimeStrategyStateGet: return "state-get";
        case MOSAICSemanticRuntimeStrategyStateSet: return "state-set";
        case MOSAICSemanticRuntimeStrategyUnsupported: return "unsupported";
    }
    return "unsupported";
}

static void MOSAICSemanticReportFirstExecution(
    Class targetClass, SEL selector, BOOL classMethod,
    MOSAICSemanticRuntimeContract* contract) {
    if (!MOSAICSemanticInitializationTraceEnabled() || targetClass == Nil ||
        selector == NULL || contract == nil) return;
    NSString* key = [NSString stringWithFormat:@"%c%@\t%@",
                     classMethod ? '+' : '-', NSStringFromClass(targetClass),
                     NSStringFromSelector(selector)];
    NSMutableSet<NSString*>* executed = MOSAICSemanticExecutedContracts();
    @synchronized (executed) {
        if ([executed containsObject:key]) return;
        [executed addObject:key];
    }
    fprintf(stderr, "[MosaicSemantic] executed contract %c[%s %s] strategy=%s\n",
            classMethod ? '+' : '-', class_getName(targetClass), sel_getName(selector),
            MOSAICSemanticRuntimeStrategyName(contract.strategy));
    fflush(stderr);
}

static NSString* MOSAICSemanticKey(NSString* className, NSString* selectorName) {
    if (className.length == 0 || selectorName.length == 0) return nil;
    return [NSString stringWithFormat:@"%@\t%@", className, selectorName];
}

static BOOL MOSAICSemanticFieldFits(NSString* value) {
    if (value == nil) return YES;
    NSData* data = [value dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    return data != nil && data.length <= kMOSAICSemanticFieldMaxBytes &&
           (data.length == 0 || memchr(data.bytes, 0, data.length) == NULL);
}

static BOOL MOSAICSemanticExecutableTrust(MOSAICSemanticRuntimeTrust trust) {
    return trust == MOSAICSemanticRuntimeTrustHostExact ||
           trust == MOSAICSemanticRuntimeTrustDifferentiallyVerified ||
           trust == MOSAICSemanticRuntimeTrustBuiltIn;
}

static BOOL MOSAICSemanticContractExecutable(MOSAICSemanticRuntimeContract* contract) {
    if (contract == nil || !MOSAICSemanticExecutableTrust(contract.trust)) return NO;
    switch (contract.strategy) {
        case MOSAICSemanticRuntimeStrategyNativeExact:
            return contract.trust == MOSAICSemanticRuntimeTrustHostExact ||
                   contract.trust == MOSAICSemanticRuntimeTrustDifferentiallyVerified ||
                   contract.trust == MOSAICSemanticRuntimeTrustBuiltIn;
        case MOSAICSemanticRuntimeStrategyNativeRenamed:
        case MOSAICSemanticRuntimeStrategyStateGet:
        case MOSAICSemanticRuntimeStrategyStateSet:
            return contract.trust == MOSAICSemanticRuntimeTrustDifferentiallyVerified ||
                   contract.trust == MOSAICSemanticRuntimeTrustBuiltIn;
        case MOSAICSemanticRuntimeStrategyUnsupported:
            return NO;
    }
    return NO;
}

static MOSAICSemanticRuntimeStrategy MOSAICSemanticParseStrategy(NSString* value) {
    if ([value isEqualToString:@"native-exact"])
        return MOSAICSemanticRuntimeStrategyNativeExact;
    if ([value isEqualToString:@"native-renamed"])
        return MOSAICSemanticRuntimeStrategyNativeRenamed;
    if ([value isEqualToString:@"state-get"])
        return MOSAICSemanticRuntimeStrategyStateGet;
    if ([value isEqualToString:@"state-set"])
        return MOSAICSemanticRuntimeStrategyStateSet;
    return MOSAICSemanticRuntimeStrategyUnsupported;
}

static MOSAICSemanticRuntimeTrust MOSAICSemanticParseTrust(NSString* value) {
    if ([value isEqualToString:@"host-exact"])
        return MOSAICSemanticRuntimeTrustHostExact;
    if ([value isEqualToString:@"differential"])
        return MOSAICSemanticRuntimeTrustDifferentiallyVerified;
    if ([value isEqualToString:@"built-in"])
        return MOSAICSemanticRuntimeTrustBuiltIn;
    if ([value isEqualToString:@"observed"])
        return MOSAICSemanticRuntimeTrustObserved;
    return MOSAICSemanticRuntimeTrustABIOnly;
}

static BOOL MOSAICSemanticUnverifiedCatalogExecutionEnabled(void) {
    if (!MosaicDiagnosticsEnabled()) return NO;
    const char* value = getenv("MOSAIC_ALLOW_UNVERIFIED_SEMANTIC_CATALOG");
    return value != NULL &&
           (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
            strcmp(value, "on") == 0 || strcmp(value, "yes") == 0);
}

static NSURL* MOSAICSemanticCatalogURL(void) {
    // An arbitrary path is a developer-only escape hatch. Production only
    // observes the generation-scoped runner cache.
    if (MosaicDiagnosticsEnabled()) {
        const char* explicitPath = getenv("MOSAIC_APPKIT_SEMANTIC_CATALOG");
        if (explicitPath != NULL && explicitPath[0] != '\0') {
            NSString* path = [NSString stringWithUTF8String:explicitPath];
            if (path.length > 0) return [NSURL fileURLWithPath:path];
        }
    }

    NSURL* runnerContainer = MosaicRunnerContainerURL();
    if (runnerContainer == nil) return nil;
    return [[[[runnerContainer URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
        URLByAppendingPathComponent:@"compat" isDirectory:YES]
        URLByAppendingPathComponent:kMOSAICSemanticCatalogFileName]
        standardizedURL];
}

static void MOSAICSemanticInstallContract(MOSAICSemanticRuntimeContract* contract) {
    if (contract == nil || contract.className.length == 0 ||
        contract.selectorName.length == 0 || contract.abiEncoding.length == 0) return;
    NSString* key = MOSAICSemanticKey(contract.className, contract.selectorName);
    if (key == nil) return;
    NSMutableDictionary* target = contract.classMethod
        ? MOSAICSemanticClassContracts()
        : MOSAICSemanticInstanceContracts();
    @synchronized (MOSAICSemanticRegistryLock()) {
        MOSAICSemanticRuntimeContract* previous = target[key];
        if (previous != nil &&
            (![previous.abiEncoding isEqualToString:contract.abiEncoding] ||
             previous.strategy != contract.strategy || previous.trust != contract.trust)) {
            // Never resolve an ambiguous semantic definition by load order.
            [target removeObjectForKey:key];
            return;
        }
        target[key] = contract;
    }
}

static void MOSAICSemanticLoadCatalog(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSURL* url = MOSAICSemanticCatalogURL();
        if (url == nil || ![NSFileManager.defaultManager fileExistsAtPath:url.path]) return;

        NSNumber* fileSize = nil;
        if (![url getResourceValue:&fileSize forKey:NSURLFileSizeKey error:nil] ||
            fileSize.unsignedIntegerValue == 0 ||
            fileSize.unsignedIntegerValue > kMOSAICSemanticCatalogMaxBytes) return;

        NSData* data = [NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:nil];
        if (data.length == 0 || data.length > kMOSAICSemanticCatalogMaxBytes) return;
        NSString* text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (text.length == 0) return;
        NSArray<NSString*>* lines = [text componentsSeparatedByCharactersInSet:
            NSCharacterSet.newlineCharacterSet];
        if (lines.count == 0 || ![lines.firstObject isEqualToString:kMOSAICSemanticCatalogHeader]) return;

        const BOOL allowExecution = MOSAICSemanticUnverifiedCatalogExecutionEnabled();
        NSUInteger accepted = 0;
        for (NSUInteger index = 1;
             index < lines.count && accepted < kMOSAICSemanticCatalogMaxRecords;
             ++index) {
            NSString* line = lines[index];
            if (line.length == 0) continue;
            NSArray<NSString*>* fields = [line componentsSeparatedByString:@"\t"];
            // kind, class, selector, ABI, strategy, trust, hostClass,
            // hostSelector, stateSlot, argumentIndex
            if (fields.count != 10) continue;

            NSString* kind = fields[0];
            NSString* className = MosaicABICatalogUnescape(fields[1]);
            NSString* selectorName = MosaicABICatalogUnescape(fields[2]);
            NSString* abi = MosaicABICatalogUnescape(fields[3]);
            NSString* strategyName = fields[4];
            NSString* trustName = fields[5];
            NSString* hostClassName = MosaicABICatalogUnescape(fields[6]);
            NSString* hostSelectorName = MosaicABICatalogUnescape(fields[7]);

            if ((![kind isEqualToString:@"I"] && ![kind isEqualToString:@"C"]) ||
                className.length == 0 || selectorName.length == 0 || abi.length == 0 ||
                !MOSAICSemanticFieldFits(className) || !MOSAICSemanticFieldFits(selectorName) ||
                !MOSAICSemanticFieldFits(abi) || !MOSAICSemanticFieldFits(hostClassName) ||
                !MOSAICSemanticFieldFits(hostSelectorName) ||
                [NSMethodSignature signatureWithObjCTypes:abi.UTF8String] == nil) continue;

            NSScanner* slotScanner = [NSScanner scannerWithString:fields[8]];
            NSScanner* argumentScanner = [NSScanner scannerWithString:fields[9]];
            unsigned long long slotValue = 0;
            unsigned long long argumentValue = 0;
            if (![slotScanner scanUnsignedLongLong:&slotValue] || !slotScanner.isAtEnd ||
                ![argumentScanner scanUnsignedLongLong:&argumentValue] || !argumentScanner.isAtEnd ||
                slotValue > 65535 || argumentValue > 17) continue;

            MOSAICSemanticRuntimeContract* contract = [[MOSAICSemanticRuntimeContract alloc] init];
            contract.className = className;
            contract.selectorName = selectorName;
            contract.abiEncoding = abi;
            contract.classMethod = [kind isEqualToString:@"C"];
            contract.strategy = MOSAICSemanticParseStrategy(strategyName);
            contract.trust = allowExecution
                ? MOSAICSemanticParseTrust(trustName)
                : MOSAICSemanticRuntimeTrustObserved;
            contract.hostClassName = hostClassName;
            contract.hostSelectorName = hostSelectorName;
            contract.stateSlot = (NSUInteger)slotValue;
            contract.argumentIndex = (NSUInteger)argumentValue;

            if (contract.strategy == MOSAICSemanticRuntimeStrategyNativeRenamed &&
                contract.hostSelectorName.length == 0) continue;
            MOSAICSemanticInstallContract(contract);
            accepted += 1;
        }

        if (MosaicDiagnosticsEnabled()) {
            fprintf(stderr,
                    "[MosaicSemantic] catalog loaded: %lu records from %s (%s)\n",
                    (unsigned long)accepted,
                    url.path.fileSystemRepresentation,
                    allowExecution ? "developer execution enabled" : "evidence-only");
            fflush(stderr);
        }
    });
}

static MOSAICSemanticRuntimeContract*
MOSAICSemanticFindContract(Class targetClass, SEL selector, BOOL classMethod) {
    if (targetClass == Nil || selector == NULL) return nil;
    MOSAICSemanticLoadCatalog();
    NSDictionary* contracts = classMethod
        ? MOSAICSemanticClassContracts()
        : MOSAICSemanticInstanceContracts();
    NSString* selectorName = NSStringFromSelector(selector);
    @synchronized (MOSAICSemanticRegistryLock()) {
        for (Class current = targetClass; current != Nil; current = class_getSuperclass(current)) {
            NSString* key = MOSAICSemanticKey(NSStringFromClass(current), selectorName);
            MOSAICSemanticRuntimeContract* contract = key != nil ? contracts[key] : nil;
            if (contract != nil) return contract;
        }
    }
    return nil;
}

static NSMethodSignature*
MOSAICSemanticExecutableMethodSignature(Class targetClass, SEL selector, BOOL classMethod) {
    MOSAICSemanticRuntimeContract* contract =
        MOSAICSemanticFindContract(targetClass, selector, classMethod);
    if (!MOSAICSemanticContractExecutable(contract)) return nil;
    return [NSMethodSignature signatureWithObjCTypes:contract.abiEncoding.UTF8String];
}

void MosaicSemanticBindHostObject(id target, id hostObject) {
    if (target == nil) return;
    objc_setAssociatedObject(target, &MOSAICSemanticHostObjectKey, hostObject,
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

void MosaicSemanticRegisterBuiltInStatePair(Class targetClass,
                                            SEL getter,
                                            const char* getterABI,
                                            SEL setter,
                                            const char* setterABI,
                                            NSUInteger stateSlot) {
    if (targetClass == Nil || getter == NULL || setter == NULL ||
        getterABI == NULL || setterABI == NULL || stateSlot > 65535 ||
        [NSMethodSignature signatureWithObjCTypes:getterABI] == nil ||
        [NSMethodSignature signatureWithObjCTypes:setterABI] == nil) return;

    MOSAICSemanticRuntimeContract* getterContract = [[MOSAICSemanticRuntimeContract alloc] init];
    getterContract.className = NSStringFromClass(targetClass);
    getterContract.selectorName = NSStringFromSelector(getter);
    getterContract.abiEncoding = [NSString stringWithUTF8String:getterABI];
    getterContract.strategy = MOSAICSemanticRuntimeStrategyStateGet;
    getterContract.trust = MOSAICSemanticRuntimeTrustBuiltIn;
    getterContract.stateSlot = stateSlot;
    MOSAICSemanticInstallContract(getterContract);

    MOSAICSemanticRuntimeContract* setterContract = [[MOSAICSemanticRuntimeContract alloc] init];
    setterContract.className = NSStringFromClass(targetClass);
    setterContract.selectorName = NSStringFromSelector(setter);
    setterContract.abiEncoding = [NSString stringWithUTF8String:setterABI];
    setterContract.strategy = MOSAICSemanticRuntimeStrategyStateSet;
    setterContract.trust = MOSAICSemanticRuntimeTrustBuiltIn;
    setterContract.stateSlot = stateSlot;
    setterContract.argumentIndex = 2;
    MOSAICSemanticInstallContract(setterContract);
}

static id MOSAICSemanticHostObject(id target) {
    return target != nil ? objc_getAssociatedObject(target, &MOSAICSemanticHostObjectKey) : nil;
}

static MOSAICSemanticStateBox* MOSAICSemanticStateForTarget(id target, BOOL create) {
    if (target == nil) return nil;
    MOSAICSemanticStateBox* state = objc_getAssociatedObject(target, &MOSAICSemanticStateKey);
    if (state == nil && create) {
        @synchronized (target) {
            state = objc_getAssociatedObject(target, &MOSAICSemanticStateKey);
            if (state == nil) {
                state = [[MOSAICSemanticStateBox alloc] init];
                objc_setAssociatedObject(target, &MOSAICSemanticStateKey, state,
                                         OBJC_ASSOCIATION_RETAIN_NONATOMIC);
            }
        }
    }
    return state;
}

static const char* MOSAICSemanticSkipQualifiers(const char* type) {
    if (type == NULL) return "";
    while (*type == 'r' || *type == 'n' || *type == 'N' || *type == 'o' ||
           *type == 'O' || *type == 'R' || *type == 'V') ++type;
    return type;
}

static id MOSAICSemanticCaptureInvocationValue(NSInvocation* invocation, NSUInteger index) {
    if (invocation == nil || index >= invocation.methodSignature.numberOfArguments) return nil;
    const char* type = MOSAICSemanticSkipQualifiers(
        [invocation.methodSignature getArgumentTypeAtIndex:index]);
    if (*type == '@' || *type == '#') {
        __unsafe_unretained id object = nil;
        [invocation getArgument:&object atIndex:index];
        return object ?: NSNull.null;
    }
    if (*type == ':') {
        SEL selector = NULL;
        [invocation getArgument:&selector atIndex:index];
        return selector != NULL ? NSStringFromSelector(selector) : NSNull.null;
    }

    NSUInteger size = 0;
    NSUInteger alignment = 0;
    NSGetSizeAndAlignment(type, &size, &alignment);
    (void)alignment;
    if (size == 0 || size > 4096) return nil;
    NSMutableData* bytes = [NSMutableData dataWithLength:size];
    [invocation getArgument:bytes.mutableBytes atIndex:index];
    return bytes;
}

static BOOL MOSAICSemanticSetInvocationReturn(NSInvocation* invocation, id storedValue) {
    if (invocation == nil) return NO;
    const char* type = MOSAICSemanticSkipQualifiers(invocation.methodSignature.methodReturnType);
    const NSUInteger length = invocation.methodSignature.methodReturnLength;
    if (*type == 'v') return length == 0;

    if (*type == '@' || *type == '#') {
        id object = storedValue == NSNull.null ? nil : storedValue;
        [invocation setReturnValue:&object];
        return YES;
    }
    if (*type == ':') {
        if (storedValue != NSNull.null && ![storedValue isKindOfClass:NSString.class]) return NO;
        SEL selector = storedValue == NSNull.null ? NULL : NSSelectorFromString((NSString*)storedValue);
        [invocation setReturnValue:&selector];
        return YES;
    }
    if (![storedValue isKindOfClass:NSData.class] || [(NSData*)storedValue length] != length) {
        return NO;
    }
    [invocation setReturnValue:((NSData*)storedValue).bytes];
    return YES;
}

static NSString* MOSAICSemanticABIDescription(NSMethodSignature* signature) {
    if (signature == nil) return @"unknown";
    NSMutableString* value = [NSMutableString stringWithFormat:@"ret=%s args=",
                              signature.methodReturnType ?: "?"];
    for (NSUInteger index = 0; index < signature.numberOfArguments; ++index) {
        if (index != 0) [value appendString:@","];
        [value appendFormat:@"%s", [signature getArgumentTypeAtIndex:index] ?: "?"];
    }
    return value;
}

static void MOSAICSemanticReportMissingContract(Class targetClass,
                                                SEL selector,
                                                BOOL classMethod) {
    if (targetClass == Nil || selector == NULL) return;
    NSMethodSignature* knownABI = MosaicExternalABIMethodSignature(targetClass, selector, classMethod);
    const char marker = classMethod ? '+' : '-';
    fprintf(stderr,
            "[MosaicSemantic] missing semantic contract %c[%s %s] unrecognized selector abi=%s\n",
            marker,
            class_getName(targetClass),
            sel_getName(selector),
            MOSAICSemanticABIDescription(knownABI).UTF8String);
    fflush(stderr);
}

static void MOSAICSemanticReportExecutionFault(Class targetClass,
                                               SEL selector,
                                               NSString* reason) {
    fprintf(stderr,
            "[MosaicSemantic] execution fault -[%s %s] reason=%s\n",
            targetClass != Nil ? class_getName(targetClass) : "<nil>",
            selector != NULL ? sel_getName(selector) : "<none>",
            reason.UTF8String ?: "unknown");
    fflush(stderr);
}

static BOOL MOSAICSemanticForwardNative(id target,
                                        NSInvocation* invocation,
                                        MOSAICSemanticRuntimeContract* contract) {
    SEL hostSelector = contract.strategy == MOSAICSemanticRuntimeStrategyNativeRenamed
        ? NSSelectorFromString(contract.hostSelectorName)
        : invocation.selector;
    if (hostSelector == NULL) return NO;

    id hostTarget = nil;
    if (contract.classMethod) {
        NSString* className = contract.hostClassName.length > 0
            ? contract.hostClassName : contract.className;
        hostTarget = NSClassFromString(className);
    } else {
        hostTarget = MOSAICSemanticHostObject(target);
    }
    if (hostTarget == nil || (hostTarget == target && hostSelector == invocation.selector)) return NO;

    Method hostMethod = contract.classMethod
        ? class_getClassMethod((Class)hostTarget, hostSelector)
        : class_getInstanceMethod(object_getClass(hostTarget), hostSelector);
    if (hostMethod == NULL) return NO;
    const char* hostEncoding = method_getTypeEncoding(hostMethod);
    if (!MosaicMethodEncodingsABIEquivalent(contract.abiEncoding.UTF8String, hostEncoding)) return NO;

    SEL original = invocation.selector;
    invocation.selector = hostSelector;
    @try {
        [invocation invokeWithTarget:hostTarget];
    } @catch (__unused NSException* exception) {
        invocation.selector = original;
        return NO;
    }
    invocation.selector = original;
    return YES;
}

static BOOL MOSAICSemanticForwardState(id target,
                                       NSInvocation* invocation,
                                       MOSAICSemanticRuntimeContract* contract) {
    MOSAICSemanticStateBox* state = MOSAICSemanticStateForTarget(target, YES);
    if (state == nil) return NO;
    NSNumber* key = @(contract.stateSlot);

    if (contract.strategy == MOSAICSemanticRuntimeStrategyStateSet) {
        NSUInteger argumentIndex = contract.argumentIndex < 2 ? 2 : contract.argumentIndex;
        id value = MOSAICSemanticCaptureInvocationValue(invocation, argumentIndex);
        if (value == nil || invocation.methodSignature.methodReturnLength != 0) return NO;
        @synchronized (state.lock) {
            state.values[key] = value;
        }
        return YES;
    }

    if (contract.strategy == MOSAICSemanticRuntimeStrategyStateGet) {
        id value = nil;
        @synchronized (state.lock) {
            value = state.values[key];
        }
        // No fabricated default: a getter without established state is still
        // semantically unknown and must fail diagnostically.
        if (value == nil) return NO;
        return MOSAICSemanticSetInvocationReturn(invocation, value);
    }
    return NO;
}

static BOOL MOSAICSemanticForwardInvocation(id target,
                                            NSInvocation* invocation,
                                            BOOL classMethod) {
    if (target == nil || invocation == nil) return NO;
    Class targetClass = classMethod ? (Class)target : [target class];
    MOSAICSemanticRuntimeContract* contract =
        MOSAICSemanticFindContract(targetClass, invocation.selector, classMethod);
    if (!MOSAICSemanticContractExecutable(contract)) return NO;

    BOOL handled = NO;
    switch (contract.strategy) {
        case MOSAICSemanticRuntimeStrategyNativeExact:
        case MOSAICSemanticRuntimeStrategyNativeRenamed:
            handled = MOSAICSemanticForwardNative(target, invocation, contract);
            break;
        case MOSAICSemanticRuntimeStrategyStateGet:
        case MOSAICSemanticRuntimeStrategyStateSet:
            handled = MOSAICSemanticForwardState(target, invocation, contract);
            break;
        case MOSAICSemanticRuntimeStrategyUnsupported:
            handled = NO;
            break;
    }
    if (!handled) {
        MOSAICSemanticReportExecutionFault(targetClass, invocation.selector,
                                           @"verified contract could not execute");
    } else {
        MOSAICSemanticReportFirstExecution(
            targetClass, invocation.selector, classMethod, contract);
    }
    return handled;
}
