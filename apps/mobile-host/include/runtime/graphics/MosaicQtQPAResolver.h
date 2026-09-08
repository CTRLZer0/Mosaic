/*
 * Mosaic — on-demand Qt QPA resolver.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Resolves an unsigned, verified arm64 Mosaic QPA matching the exact guest
/// Qt version and QPlatformIntegration feature fingerprint. Resolution order:
/// persistent cache, exact embedded artifact, HTTPS catalog. The returned
/// bytes still pass through Mosaic's normal guest patch/sign pipeline.
FOUNDATION_EXPORT NSData* _Nullable MOSAICResolveQtQPA(
    NSString* qtVersion,
    NSArray<NSString*>* disabledFeatures,
    NSString* _Nullable * _Nullable diagnostic,
    NSError** error);

NS_ASSUME_NONNULL_END
