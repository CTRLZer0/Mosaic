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

// Analysis-only bind targets. Discovery never exposes these as code seeds;
// they only need to stay non-zero and clear of any real mapped range so the
// decoded chain metadata is meaningful.
constexpr uint64_t kSyntheticBindBase = uint64_t{1} << 24U;

}  // namespace

core::Status MachOFixupDiscovery::discover(const MappedImage& image,
                                           ChainedFixupsInfo& out) const {
    out = {};
    if (!image.info().chainedFixups.has_value() &&
        !image.info().dyldInfo.has_value()) {
        return core::Status::ok();
    }

    MappedImage scratch = image;
    const SymbolResolver analysisResolver = [](const ImportedSymbol& imported) {
        (void)imported;
        return std::optional<uint64_t>{kSyntheticBindBase};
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
