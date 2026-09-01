/*
 * Mosaic — ARM32 Mach-O export trie decoder.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: decode LC_DYLD_EXPORTS_TRIE / dyld-info exports for validated
 * ARMv7/ARMv7s slices into ImageInfo::exports.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

class MachO32Exports {
public:
    static core::Status decode(const std::string& path, ImageInfo& image);
};

}  // namespace mosaic::loader
