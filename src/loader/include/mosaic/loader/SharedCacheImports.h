/*
 * Mosaic — shared-cache extracted Mach-O import decoding.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: resolves imports described by LC_SYMTAB / LC_DYSYMTAB indirect
 * symbols for images extracted from a dyld shared cache that no longer contain
 * embedded LC_DYLD_INFO or LC_DYLD_CHAINED_FIXUPS metadata.
 */
#pragma once

#include <string>

#include <mosaic/core/Status.h>
#include <mosaic/loader/ChainedFixups.h>

namespace mosaic::loader {

class SharedCacheImports {
public:
    // Decode undefined external symbols and bind provable non-lazy pointer
    // slots from LC_DYSYMTAB sections (__got, __auth_got, __stubs, ...).
    //
    // out.applied remains false: the image's compact cache slide pointers and
    // synthetic shared stub GOT region are not fully reconstructible from the
    // extracted image alone, so this path is for dependency/import auditing
    // and accurate unresolved-import reporting, never a claim that the image
    // is relocated for execution.
    core::Status apply(const std::string& path, MappedImage& image,
                       const SymbolResolver& resolver, ChainedFixupsInfo& out) const;
};

}  // namespace mosaic::loader
