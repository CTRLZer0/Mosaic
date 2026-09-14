/*
 * Mosaic — read-only ARM32 classic dyld import discovery.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachO32Imports.h>

#include <mosaic/loader/MachO32BindDecoder.h>

#include <utility>

namespace mosaic::loader {
namespace {

core::Status appendStreamImports(const std::string& path,
                                 const ImageInfo& image,
                                 MachO32BindStream stream,
                                 std::vector<ImportedSymbol>& out) {
    return MachO32BindDecoder::decode(
        path, image, stream,
        [&](const MachO32BindOperation& operation) -> core::Status {
            ImportedSymbol imported;
            imported.name = operation.symbolName;
            imported.libraryOrdinal = operation.libraryOrdinal;
            imported.addend = operation.addend;
            imported.weakImport = operation.weakImport;
            imported.lazyBind = operation.lazyBind;
            out.push_back(std::move(imported));
            return core::Status::ok();
        });
}

}  // namespace

core::Status MachO32Imports::decode(const std::string& path,
                                    const ImageInfo& image,
                                    std::vector<ImportedSymbol>& out) {
    if (image.chainedFixups.has_value()) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "classic ARM32 import discovery does not support LC_DYLD_CHAINED_FIXUPS");
    }

    std::vector<ImportedSymbol> decoded;

    auto status = appendStreamImports(path, image, MachO32BindStream::Regular, decoded);
    if (!status) return status;
    status = appendStreamImports(path, image, MachO32BindStream::Weak, decoded);
    if (!status) return status;
    status = appendStreamImports(path, image, MachO32BindStream::Lazy, decoded);
    if (!status)
        return status;

    out = std::move(decoded);
    return core::Status::ok();
}

}  // namespace mosaic::loader
