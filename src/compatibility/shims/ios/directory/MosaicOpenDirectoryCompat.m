/*
 * Mosaic — dedicated macOS compatibility provider.
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */

#import <Foundation/Foundation.h>
#define MOSAIC_OD_STUB_CLASS(name) @interface name : NSObject @end @implementation name @end
#define MOSAIC_OD_STUB_CONSTANT(name) __attribute__((visibility("default"))) const void* name = NULL
MOSAIC_OD_STUB_CLASS(ODNode)
MOSAIC_OD_STUB_CLASS(ODQuery)
MOSAIC_OD_STUB_CLASS(ODRecord)
MOSAIC_OD_STUB_CLASS(ODSession)
MOSAIC_OD_STUB_CONSTANT(kODAttributeTypeAllAttributes);
MOSAIC_OD_STUB_CONSTANT(kODAttributeTypeAltSecurityIdentities);
MOSAIC_OD_STUB_CONSTANT(kODAttributeTypeMetaRecordName);
MOSAIC_OD_STUB_CONSTANT(kODAttributeTypeRecordName);
MOSAIC_OD_STUB_CONSTANT(kODAttributeTypeStandardOnly);
MOSAIC_OD_STUB_CONSTANT(kODAttributeTypeUniqueID);
MOSAIC_OD_STUB_CONSTANT(kODRecordTypeGroups);
MOSAIC_OD_STUB_CONSTANT(kODRecordTypeUsers);
