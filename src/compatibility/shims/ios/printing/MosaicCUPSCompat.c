/*
 * Mosaic — canonical libcups.2 compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: ME.framework/ME CUPS, HTTP and IPP fallback surface.
 */

#include <stdint.h>

// Printing services are not available to iOS-hosted macOS guests yet. Keep the
// existing loader-safe zero-return behavior, but scope it to the provider that
// owns libcups.2 instead of leaking these symbols from the generic MC facade.
#define MOSAIC_CUPS_STUB_FUNCTION(name) \
    __attribute__((visibility("default"))) uintptr_t name(void) { return 0; }

MOSAIC_CUPS_STUB_FUNCTION(cupsCancelJob2)
MOSAIC_CUPS_STUB_FUNCTION(cupsCheckDestSupported)
MOSAIC_CUPS_STUB_FUNCTION(cupsCopyDest)
MOSAIC_CUPS_STUB_FUNCTION(cupsCopyDestInfo)
MOSAIC_CUPS_STUB_FUNCTION(cupsDoRequest)
MOSAIC_CUPS_STUB_FUNCTION(cupsEnumDests)
MOSAIC_CUPS_STUB_FUNCTION(cupsFindDestDefault)
MOSAIC_CUPS_STUB_FUNCTION(cupsFindDestSupported)
MOSAIC_CUPS_STUB_FUNCTION(cupsFreeDestInfo)
MOSAIC_CUPS_STUB_FUNCTION(cupsFreeDests)
MOSAIC_CUPS_STUB_FUNCTION(cupsGetNamedDest)
MOSAIC_CUPS_STUB_FUNCTION(cupsGetOption)
MOSAIC_CUPS_STUB_FUNCTION(cupsGetResponse)
MOSAIC_CUPS_STUB_FUNCTION(cupsLastError)
MOSAIC_CUPS_STUB_FUNCTION(cupsLastErrorString)
MOSAIC_CUPS_STUB_FUNCTION(cupsLocalizeDestValue)
MOSAIC_CUPS_STUB_FUNCTION(cupsSendRequest)
MOSAIC_CUPS_STUB_FUNCTION(cupsServer)
MOSAIC_CUPS_STUB_FUNCTION(cupsUser)
MOSAIC_CUPS_STUB_FUNCTION(cupsUserAgent)
MOSAIC_CUPS_STUB_FUNCTION(cupsWriteRequestData)
MOSAIC_CUPS_STUB_FUNCTION(httpClose)
MOSAIC_CUPS_STUB_FUNCTION(httpConnect2)
MOSAIC_CUPS_STUB_FUNCTION(ippAddBoolean)
MOSAIC_CUPS_STUB_FUNCTION(ippAddCollection)
MOSAIC_CUPS_STUB_FUNCTION(ippAddCollections)
MOSAIC_CUPS_STUB_FUNCTION(ippAddInteger)
MOSAIC_CUPS_STUB_FUNCTION(ippAddRange)
MOSAIC_CUPS_STUB_FUNCTION(ippAddString)
MOSAIC_CUPS_STUB_FUNCTION(ippAddStrings)
MOSAIC_CUPS_STUB_FUNCTION(ippCopyAttribute)
MOSAIC_CUPS_STUB_FUNCTION(ippDelete)
MOSAIC_CUPS_STUB_FUNCTION(ippDeleteAttribute)
MOSAIC_CUPS_STUB_FUNCTION(ippFindAttribute)
MOSAIC_CUPS_STUB_FUNCTION(ippFirstAttribute)
MOSAIC_CUPS_STUB_FUNCTION(ippGetCollection)
MOSAIC_CUPS_STUB_FUNCTION(ippGetCount)
MOSAIC_CUPS_STUB_FUNCTION(ippGetGroupTag)
MOSAIC_CUPS_STUB_FUNCTION(ippGetInteger)
MOSAIC_CUPS_STUB_FUNCTION(ippGetName)
MOSAIC_CUPS_STUB_FUNCTION(ippGetRange)
MOSAIC_CUPS_STUB_FUNCTION(ippGetResolution)
MOSAIC_CUPS_STUB_FUNCTION(ippGetStatusCode)
MOSAIC_CUPS_STUB_FUNCTION(ippGetString)
MOSAIC_CUPS_STUB_FUNCTION(ippNew)
MOSAIC_CUPS_STUB_FUNCTION(ippNewRequest)
MOSAIC_CUPS_STUB_FUNCTION(ippNextAttribute)
MOSAIC_CUPS_STUB_FUNCTION(ippPort)
MOSAIC_CUPS_STUB_FUNCTION(ippSetVersion)
MOSAIC_CUPS_STUB_FUNCTION(ippValidteAttributes)
MOSAIC_CUPS_STUB_FUNCTION(pwgMediaForSize)

#undef MOSAIC_CUPS_STUB_FUNCTION
