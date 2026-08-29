/*
 * Mosaic — AppKit runtime surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: selector diagnostics and ABI-safe adaptive optional-surface fallback.
 * Changelog:
 * - 2026-08-30 — infer missing selector ABIs from the live Objective-C runtime and fail soft only when unambiguous.
 * - 2026-08-29 — load Qt OpenGL drawable-view, palette and exact NSOpenGL contracts.
 * - 2026-08-29 — disable expensive Qt plugin/QPA tracing unless Mosaic diagnostics are explicitly enabled.
 * - 2026-08-29 — load the multi-window Qt lifecycle bridge.
 * - 2026-08-29 — load the Qt Cocoa modal-session bridge.
 * - 2026-08-29 — load Qt 6.8 window bootstrap extras.
 * - 2026-08-29 — load the ABI-correct Qt Cocoa window compatibility contract.
 * - 2026-08-28 — stop fabricating ABI-unsafe signatures for unknown selectors.
 * - 2026-08-28 — extract the fallback runtime from the AppKit facade.
 */

#import "MosaicAppKitCompatPrivate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static NSUInteger MosaicAppKitTraceCount = 0;
static const NSUInteger kMosaicAdaptiveSelectorCacheLimit = 8192;

static BOOL MosaicDiagnosticsEnabled(void) {
    const char* value = getenv("MOSAIC_DIAGNOSTICS");
    return value != NULL &&
           (strcmp(value, "1") == 0 || strcmp(value, "true") == 0 ||
            strcmp(value, "on") == 0 || strcmp(value, "yes") == 0);
}

// The runner used to force Qt's most verbose plugin and QPA categories for all
// launches. That is useful while bringing up a new application but produces a
// large amount of pipe traffic and persistent log I/O for normal sessions. This
// constructor runs after the AppKit compatibility framework is loaded and before
// the guest main entry point, so production launches become quiet without
// changing the runner's explicit MOSAIC_DIAGNOSTICS=1 troubleshooting mode.
__attribute__((constructor))
static void MosaicApplyQtDiagnosticsPolicy(void) {
    if (MosaicDiagnosticsEnabled()) return;
    setenv("QT_DEBUG_PLUGINS", "0", 1);
    setenv("QT_LOGGING_RULES", "qt.qpa.*=false", 1);
}

void MosaicTraceAppKit(const char* phase, Class objectClass, SEL selector) {
    if (MosaicAppKitTraceCount >= 256) return;
    MosaicAppKitTraceCount += 1;
    fprintf(stderr, "[MosaicAppKit] %s class=%s selector=%s\n",
            phase,
            objectClass != Nil ? class_getName(objectClass) : "<nil>",
            selector != NULL ? sel_getName(selector) : "<none>");
    fflush(stderr);
}

static BOOL MosaicLegacyPermissiveFallbackEnabled(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char* value = getenv("MOSAIC_APPKIT_PERMISSIVE_FALLBACK");
        enabled = value != NULL && strcmp(value, "1") == 0 ? 1 : 0;
        if (enabled) {
            fprintf(stderr,
                    "[MosaicAppKit] WARNING: permissive selector fallback is enabled; "
                    "unknown selector ABIs are not guaranteed safe\n");
            fflush(stderr);
        }
    }
    return enabled != 0;
}

static BOOL MosaicAdaptiveABIFallbackEnabled(void) {
    static int enabled = -1;
    if (enabled < 0) {
        const char* value = getenv("MOSAIC_APPKIT_ADAPTIVE_ABI_FALLBACK");
        // Safe inference is enabled by default. Set the variable to 0/off/no to
        // return to strict missing-selector behavior for differential testing.
        enabled = value == NULL ||
                  !(strcmp(value, "0") == 0 || strcmp(value, "off") == 0 ||
                    strcmp(value, "no") == 0 || strcmp(value, "false") == 0);
    }
    return enabled != 0;
}

// Compatibility escape hatch for diagnostics only. The old implementation
// synthesized an object-returning signature for every selector, including
// scalar and struct APIs. Keeping that behavior as the default can corrupt the
// Objective-C call ABI. Unknown selectors now use the adaptive ABI resolver
// first and reach this legacy mode only when explicitly requested.
static NSMethodSignature* MosaicLegacyFallbackSignature(SEL selector) {
    NSMutableString* types = [NSMutableString stringWithString:@"@@:"];
    NSString* name = NSStringFromSelector(selector);
    for (NSUInteger index = 0; index < name.length; ++index) {
        if ([name characterAtIndex:index] == ':') [types appendString:@"@"];
    }
    return [NSMethodSignature signatureWithObjCTypes:types.UTF8String];
}

static const char* MosaicSkipTypeQualifiers(const char* type) {
    if (type == NULL) return "";
    while (*type == 'r' || *type == 'n' || *type == 'N' || *type == 'o' ||
           *type == 'O' || *type == 'R' || *type == 'V') {
        ++type;
    }
    return type;
}

static BOOL MosaicPointerLikeType(char type) {
    return type == '@' || type == '#' || type == ':' || type == '*' || type == '^' || type == '?';
}

static BOOL MosaicIntegerType(char type) {
    switch (type) {
        case 'c': case 'C': case 's': case 'S': case 'i': case 'I':
        case 'l': case 'L': case 'q': case 'Q': case 'B':
            return YES;
        default:
            return NO;
    }
}

// Compare calling convention, not semantic type names. Object/class/selector/
// pointer values all occupy the same ARM64 general-purpose register class.
// Integers are compatible only when their ABI size/alignment match. Floating
// point and aggregate types remain strict because confusing those classes can
// corrupt register marshalling during Objective-C forwarding.
static BOOL MosaicTypesABIEquivalent(const char* left, const char* right) {
    left = MosaicSkipTypeQualifiers(left);
    right = MosaicSkipTypeQualifiers(right);
    if (strcmp(left, right) == 0) return YES;
    if (*left == '\0' || *right == '\0') return NO;

    if (MosaicPointerLikeType(*left) && MosaicPointerLikeType(*right)) return YES;
    if (MosaicIntegerType(*left) && MosaicIntegerType(*right)) {
        NSUInteger leftSize = 0, leftAlignment = 0;
        NSUInteger rightSize = 0, rightAlignment = 0;
        NSGetSizeAndAlignment(left, &leftSize, &leftAlignment);
        NSGetSizeAndAlignment(right, &rightSize, &rightAlignment);
        return leftSize == rightSize && leftAlignment == rightAlignment;
    }
    return NO;
}

static BOOL MosaicMethodEncodingsABIEquivalent(const char* left, const char* right) {
    if (left == NULL || right == NULL) return NO;
    NSMethodSignature* a = [NSMethodSignature signatureWithObjCTypes:left];
    NSMethodSignature* b = [NSMethodSignature signatureWithObjCTypes:right];
    if (a == nil || b == nil || a.numberOfArguments != b.numberOfArguments) return NO;
    if (!MosaicTypesABIEquivalent(a.methodReturnType, b.methodReturnType)) return NO;
    for (NSUInteger index = 0; index < a.numberOfArguments; ++index) {
        if (!MosaicTypesABIEquivalent([a getArgumentTypeAtIndex:index],
                                      [b getArgumentTypeAtIndex:index])) return NO;
    }
    return YES;
}

static NSMutableDictionary<NSString*, id>* MosaicAdaptiveInstanceSignatures(void) {
    static NSMutableDictionary<NSString*, id>* signatures;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ signatures = [NSMutableDictionary dictionary]; });
    return signatures;
}

static NSMutableDictionary<NSString*, id>* MosaicAdaptiveClassSignatures(void) {
    static NSMutableDictionary<NSString*, id>* signatures;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ signatures = [NSMutableDictionary dictionary]; });
    return signatures;
}

static NSObject* MosaicAdaptiveSignatureLock(void) {
    static NSObject* lock;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ lock = [[NSObject alloc] init]; });
    return lock;
}

static void MosaicRecordCandidateEncoding(NSMutableDictionary<NSString*, id>* cache,
                                          SEL selector,
                                          const char* encoding) {
    if (selector == NULL || encoding == NULL || cache.count >= kMosaicAdaptiveSelectorCacheLimit) return;
    NSString* key = NSStringFromSelector(selector);
    NSString* candidate = [NSString stringWithUTF8String:encoding];
    if (key.length == 0 || candidate.length == 0) return;

    id previous = cache[key];
    if (previous == nil) {
        cache[key] = candidate;
        return;
    }
    if (previous == NSNull.null) return;
    if (![previous isKindOfClass:NSString.class] ||
        !MosaicMethodEncodingsABIEquivalent(((NSString*)previous).UTF8String,
                                             candidate.UTF8String)) {
        cache[key] = NSNull.null;
    }
}

static void MosaicIndexMethodList(Class owner,
                                  BOOL classMethods,
                                  NSMutableDictionary<NSString*, id>* cache) {
    if (owner == Nil) return;
    Class methodOwner = classMethods ? object_getClass(owner) : owner;
    if (methodOwner == Nil) return;
    unsigned int count = 0;
    Method* methods = class_copyMethodList(methodOwner, &count);
    for (unsigned int index = 0; index < count; ++index) {
        Method method = methods[index];
        MosaicRecordCandidateEncoding(cache,
                                      method_getName(method),
                                      method_getTypeEncoding(method));
    }
    free(methods);
}

static void MosaicIndexProtocolMethodList(Protocol* protocol,
                                          BOOL required,
                                          BOOL instance,
                                          NSMutableDictionary<NSString*, id>* cache) {
    unsigned int count = 0;
    struct objc_method_description* methods =
        protocol_copyMethodDescriptionList(protocol, required, instance, &count);
    for (unsigned int index = 0; index < count; ++index) {
        MosaicRecordCandidateEncoding(cache, methods[index].name, methods[index].types);
    }
    free(methods);
}

static void MosaicBuildAdaptiveABIIndex(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSMutableDictionary* instanceCache = MosaicAdaptiveInstanceSignatures();
        NSMutableDictionary* classCache = MosaicAdaptiveClassSignatures();

        int classCount = objc_getClassList(NULL, 0);
        if (classCount > 0) {
            Class* classes = calloc((size_t)classCount, sizeof(Class));
            if (classes != NULL) {
                classCount = objc_getClassList(classes, classCount);
                for (int index = 0; index < classCount; ++index) {
                    MosaicIndexMethodList(classes[index], NO, instanceCache);
                    MosaicIndexMethodList(classes[index], YES, classCache);
                }
                free(classes);
            }
        }

        unsigned int protocolCount = 0;
        Protocol* __unsafe_unretained* protocols = objc_copyProtocolList(&protocolCount);
        for (unsigned int index = 0; index < protocolCount; ++index) {
            Protocol* protocol = protocols[index];
            MosaicIndexProtocolMethodList(protocol, YES, YES, instanceCache);
            MosaicIndexProtocolMethodList(protocol, NO, YES, instanceCache);
            MosaicIndexProtocolMethodList(protocol, YES, NO, classCache);
            MosaicIndexProtocolMethodList(protocol, NO, NO, classCache);
        }
        free(protocols);

        if (MosaicDiagnosticsEnabled()) {
            fprintf(stderr,
                    "[MosaicAppKit] adaptive ABI index ready: instance=%lu class=%lu\n",
                    (unsigned long)instanceCache.count,
                    (unsigned long)classCache.count);
            fflush(stderr);
        }
    });
}

static NSMethodSignature* MosaicAdaptiveMethodSignature(SEL selector, BOOL classMethod) {
    if (!MosaicAdaptiveABIFallbackEnabled() || selector == NULL) return nil;
    MosaicBuildAdaptiveABIIndex();
    NSMutableDictionary* cache = classMethod
        ? MosaicAdaptiveClassSignatures()
        : MosaicAdaptiveInstanceSignatures();
    id value = nil;
    @synchronized (MosaicAdaptiveSignatureLock()) {
        value = cache[NSStringFromSelector(selector)];
    }
    if (![value isKindOfClass:NSString.class]) return nil;
    return [NSMethodSignature signatureWithObjCTypes:((NSString*)value).UTF8String];
}

static void MosaicReturnZero(NSInvocation* invocation) {
    const NSUInteger length = invocation.methodSignature.methodReturnLength;
    if (length == 0) return;
    void* zero = calloc(1, length);
    if (zero != NULL) {
        [invocation setReturnValue:zero];
        free(zero);
    }
}

@implementation MOSAICAppKitStub
- (NSMethodSignature*)methodSignatureForSelector:(SEL)selector {
    NSMethodSignature* signature = [super methodSignatureForSelector:selector];
    if (signature != nil) return signature;

    signature = MosaicAdaptiveMethodSignature(selector, NO);
    if (signature != nil) {
        MosaicTraceAppKit("adaptive selector", object_getClass(self), selector);
        return signature;
    }

    MosaicTraceAppKit("missing selector", object_getClass(self), selector);
    return MosaicLegacyPermissiveFallbackEnabled()
        ? MosaicLegacyFallbackSignature(selector)
        : nil;
}

- (void)forwardInvocation:(NSInvocation*)invocation {
    if (MosaicAdaptiveMethodSignature(invocation.selector, NO) != nil ||
        MosaicLegacyPermissiveFallbackEnabled()) {
        MosaicReturnZero(invocation);
        return;
    }
    [self doesNotRecognizeSelector:invocation.selector];
}

+ (NSMethodSignature*)methodSignatureForSelector:(SEL)selector {
    NSMethodSignature* signature = [super methodSignatureForSelector:selector];
    if (signature != nil) return signature;

    signature = MosaicAdaptiveMethodSignature(selector, YES);
    if (signature != nil) {
        MosaicTraceAppKit("adaptive class selector", self, selector);
        return signature;
    }

    MosaicTraceAppKit("missing class selector", self, selector);
    return MosaicLegacyPermissiveFallbackEnabled()
        ? MosaicLegacyFallbackSignature(selector)
        : nil;
}

+ (void)forwardInvocation:(NSInvocation*)invocation {
    if (MosaicAdaptiveMethodSignature(invocation.selector, YES) != nil ||
        MosaicLegacyPermissiveFallbackEnabled()) {
        MosaicReturnZero(invocation);
        return;
    }
    [self doesNotRecognizeSelector:invocation.selector];
}
@end

// Kept as includes instead of additional Xcode sources so the compatibility
// surfaces remain part of the same runtime target in both generated and
// checked-in project configurations.
#include "MosaicAppKitQtWindow.inc"
#include "MosaicAppKitQtWindowExtras.inc"
#include "MosaicAppKitQtModal.inc"
#include "MosaicAppKitQtWindowLifecycle.inc"
#include "MosaicAppKitQtColors.inc"
#include "MosaicAppKitQtOpenGLView.inc"
#include "MosaicAppKitQtOpenGL.inc"
#include "MosaicAppKitQtOpenGLABI.inc"
