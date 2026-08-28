/*
 * Mosaic — AppKit runtime surface
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: selector fallback, tracing, and the shared optional-surface base class.
 * Changelog:
 * - 2026-08-28 — extract the fallback runtime from the AppKit facade.
 */

#import "MosaicAppKitCompatPrivate.h"

#include <stdio.h>
#include <stdlib.h>

static NSMethodSignature* MosaicFallbackSignature(SEL selector) {
    NSMutableString* types = [NSMutableString stringWithString:@"@@:"];
    NSString* name = NSStringFromSelector(selector);
    for (NSUInteger index = 0; index < name.length; ++index) {
        if ([name characterAtIndex:index] == ':') {
            [types appendString:@"@"];
        }
    }
    return [NSMethodSignature signatureWithObjCTypes:types.UTF8String];
}

static NSUInteger MosaicAppKitTraceCount = 0;

void MosaicTraceAppKit(const char* phase, Class objectClass, SEL selector) {
    if (MosaicAppKitTraceCount >= 256) {
        return;
    }
    MosaicAppKitTraceCount += 1;
    fprintf(stderr, "[MosaicAppKit] %s class=%s selector=%s\n",
            phase,
            objectClass != Nil ? class_getName(objectClass) : "<nil>",
            selector != NULL ? sel_getName(selector) : "<none>");
    fflush(stderr);
}

static void MosaicReturnZero(NSInvocation* invocation) {
    NSUInteger length = invocation.methodSignature.methodReturnLength;
    if (length == 0) {
        return;
    }
    void* zero = calloc(1, length);
    [invocation setReturnValue:zero];
    free(zero);
}

@implementation MOSAICAppKitStub
- (NSMethodSignature*)methodSignatureForSelector:(SEL)selector {
    NSMethodSignature* signature = [super methodSignatureForSelector:selector];
    if (signature == nil) {
        MosaicTraceAppKit("fallback", object_getClass(self), selector);
        signature = MosaicFallbackSignature(selector);
    }
    return signature;
}
- (void)forwardInvocation:(NSInvocation*)invocation {
    MosaicReturnZero(invocation);
}
+ (NSMethodSignature*)methodSignatureForSelector:(SEL)selector {
    NSMethodSignature* signature = [super methodSignatureForSelector:selector];
    if (signature == nil) {
        MosaicTraceAppKit("class fallback", self, selector);
        signature = MosaicFallbackSignature(selector);
    }
    return signature;
}
+ (void)forwardInvocation:(NSInvocation*)invocation {
    MosaicReturnZero(invocation);
}
@end

