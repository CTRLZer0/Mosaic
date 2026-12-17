#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::loader {

struct ImportedSymbol {
    std::string name;
    int32_t libraryOrdinal = 0;
    int64_t addend = 0;
    bool weakImport = false;
    bool lazyBind = false;
};

enum class FixupKind {
    Rebase,
    Bind,
};

enum class FixupEncoding {
    None,
    Chained,
    LegacyDyldInfo,
    SharedCacheImports,
    SharedCacheRelocation,
};

struct FixupRecord {
    FixupKind kind = FixupKind::Rebase;
    uint64_t preferredLocation = 0;
    uint64_t runtimeLocation = 0;
    uint64_t targetAddress = 0;
    uint64_t relocatedValue = 0;
    uint32_t importIndex = 0;
    uint16_t pointerFormat = 0;
    uint16_t diversity = 0;
    uint8_t key = 0;
    bool addressDiversity = false;
    bool authenticationRequired = false;
    std::string symbolName;
};

struct ChainedFixupsInfo {
    bool present = false;
    bool applied = false;
    FixupEncoding encoding = FixupEncoding::None;
    std::vector<ImportedSymbol> imports;
    std::vector<FixupRecord> fixups;

    size_t rebaseCount() const;
    size_t bindCount() const;
    size_t authenticatedCount() const;
};

using SymbolResolver =
    std::function<std::optional<uint64_t>(const ImportedSymbol& importedSymbol)>;
using AuthenticatedPointerSigner =
    std::function<std::optional<uint64_t>(uint64_t targetAddress, const FixupRecord& fixup)>;

class ChainedFixups {
public:
    core::Status apply(const std::string& path, MappedImage& image,
                       const SymbolResolver& resolver, ChainedFixupsInfo& out,
                       const AuthenticatedPointerSigner& pointerSigner = {}) const;
};

}  // namespace mosaic::loader
