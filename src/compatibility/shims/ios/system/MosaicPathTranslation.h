// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <stddef.h>

#if defined(__GNUC__)
#define MOSAIC_PATH_TRANSLATION_INTERNAL __attribute__((visibility("hidden")))
#else
#define MOSAIC_PATH_TRANSLATION_INTERNAL
#endif

MOSAIC_PATH_TRANSLATION_INTERNAL
int mosaicNormalizeGuestAbsolute(const char* path, char* output, size_t outputCapacity);
MOSAIC_PATH_TRANSLATION_INTERNAL
const char* mosaicTranslatePath(const char* path, char* storage, size_t storageCapacity);
MOSAIC_PATH_TRANSLATION_INTERNAL
const char* mosaicGuestPathFromNative(const char* nativePath);
