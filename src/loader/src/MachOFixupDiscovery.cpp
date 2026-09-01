/*
 * Mosaic — non-mutating Mach-O fixup discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachOFixupDiscovery.h>

#include <optional>

#include <mosaic/loader/LegacyDyldFixups.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::loader {
namespace {

// Midpoint of the 64-bit address space leaves the complete signed int64 addend
// range representable. It is used only on the private analysis copy so bind
// records can be decoded without pretending that imported symbols are resolved.
constexpr uint64_t kSyntheticBindAddress = uint64_t{1} << 63U;

}  // namespace

core::Status MachOFixupDiscovery::discover(const MappedImage& image,
                                           ChainedFixupsInfo& out) const {
    out = {};
    if (!image.info().chainedFixups.has_value() &&
        !image.info().dyldInfo.has_value()) {
        return core::Status::ok();
    }

    MappedImage scratch = image;
    const SymbolResolver analysisResolver = [](const ImportedSymbol&) {
        return std::optional<uint64_t>{kSyntheticBindAddress};
    };
    const AuthenticatedPointerSigner analysisSigner =
        [](uint64_t targetAddress, const FixupRecord&) {
            // Authentication belongs to the real load/sign path. Discovery is
            // non-mutating from the caller's perspective and needs only the
            // decoded target metadata, so the scratch copy keeps raw targets.
            return std::optional<uint64_t>{targetAddress};
        };

    if (image.info().chainedFixups.has_value()) {
        return ChainedFixups().apply(image.info().path, scratch,
                                     analysisResolver, out, analysisSigner);
    }
    return LegacyDyldFixups().apply(image.info().path, scratch,
                                    analysisResolver, out);
}

}  // namespace mosaic::loader
