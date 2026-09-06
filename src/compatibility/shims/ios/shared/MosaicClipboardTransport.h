/*
 * Mosaic — unified cross-process clipboard transport.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSString* const MOSAICClipboardTransportAppGroupIdentifier;
FOUNDATION_EXPORT const char* const MOSAICClipboardTransportDarwinNotification;

FOUNDATION_EXPORT NSDictionary* _Nullable MOSAICClipboardTransportReadState(void);
FOUNDATION_EXPORT NSString* _Nullable MOSAICClipboardTransportReadString(void);
FOUNDATION_EXPORT BOOL MOSAICClipboardTransportWriteString(NSString* text, NSString* source);

NS_ASSUME_NONNULL_END
