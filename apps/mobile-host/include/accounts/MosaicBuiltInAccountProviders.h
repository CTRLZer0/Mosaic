/*
 * Mosaic — built-in account providers.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

/// Registers Mosaic-shipped account adapters with the provider-neutral account
/// core. This keeps concrete services out of AccountService itself.
FOUNDATION_EXPORT void MOSAICRegisterBuiltInAccountProviders(void);

NS_ASSUME_NONNULL_END
