/*
 * Mosaic — read-only ARM32 classic dyld import discovery.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/ChainedFixups.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::loader {

class MachO32Imports {
public:
    // Decodes regular, weak and lazy LC_DYLD_INFO bind streams without
    // materializing or mutating the guest image. ImportedSymbol preserves the
    // dylib ordinal/addend/weak/lazy metadata needed by compatibility tooling.
    static core::Status decode(const std::string& path, const ImageInfo& image,
                               std::vector<ImportedSymbol>& out);
};

}  // namespace mosaic::loader
