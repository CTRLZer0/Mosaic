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

// Keep a margin around synthetic analysis-only bind addresses. The chained
// format may add a second small pointer-local addend after the import addend.
constexpr uint64_t kSyntheticBindMargin = uint64_t{1} << 24U;
constexpr uint64_t kSyntheticNegativeBase = (uint64_t{1} << 63U) +
                                             kSyntheticBindMargin;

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
        // Choose the synthetic base from the sign of the import addend so the
        // real parser can execute its normal checked-add path without turning
        // an unresolved bind into a discovery failure. Bind targets remain
        // analysis-only and are never exposed as code seeds.
        return std::optional<uint64_t>{
            imported.addend < 0 ? kSyntheticNegativeBase : kSyntheticBindMargin};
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
