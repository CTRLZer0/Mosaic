/*
 * Mosaic — Foundation desktop compatibility
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: small Foundation APIs present on macOS but absent from current iOS.
 */

#import "MosaicFoundationSwiftCompatBridge.h"
#import <Foundation/NSString.h>
#import <objc/runtime.h>

NSAffineTransform *MosaicFoundationCreateAffineTransform(
    CGFloat m11, CGFloat m12, CGFloat m21, CGFloat m22, CGFloat tX, CGFloat tY) {
    Class cls = objc_getClass("NSAffineTransform");
    if (cls == Nil) return nil;
    NSAffineTransform *transform = [[cls alloc] init];
    if (transform == nil) return nil;
    NSAffineTransformStruct value = {m11, m12, m21, m22, tX, tY};
    if ([transform respondsToSelector:@selector(setTransformStruct:)]) {
        transform.transformStruct = value;
    }
    return transform;
}

// Foundation's historical representation is a quoted four-byte HFS type,
// e.g. 'TEXT'. Non-printing bytes use the same lowercase \uXXXX escaping.
__attribute__((visibility("default"), used))
NSString *NSFileTypeForHFSTypeCode(uint32_t code) {
    if (code == 0) return @"''";
    NSMutableString *result = [NSMutableString stringWithString:@"'"];
    for (int shift = 24; shift >= 0; shift -= 8) {
        unsigned char byte = (unsigned char)((code >> shift) & 0xffu);
        if (byte >= 0x20 && byte <= 0x7e && byte != '\\' && byte != '\'') {
            [result appendFormat:@"%c", byte];
        } else if (byte == '\\') {
            [result appendString:@"\\\\"];
        } else if (byte == '\'') {
            [result appendString:@"\\'"];
        } else {
            [result appendFormat:@"\\u%04x", (unsigned)byte];
        }
    }
    [result appendString:@"'"];
    return result;
}
