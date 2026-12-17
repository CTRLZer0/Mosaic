/*
 * Mosaic — sparse segment and shared-cache extracted image loader tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>
#include <mosaic/loader/SharedCacheImports.h>
#include <mosaic/loader/SharedCacheRelocation.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

class TemporaryFile {
public:
    explicit TemporaryFile(std::span<const uint8_t> contents) {
        static unsigned int ordinal = 0;
        const auto nonce =
            std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                ("mosaic-shared-cache-loader-" + std::to_string(nonce) + "-" +
                 std::to_string(ordinal++) + ".bin");
        std::ofstream output(path_, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(contents.data()),
                     static_cast<std::streamsize>(contents.size()));
        require(static_cast<bool>(output), "fixture writes to disk");
    }

    ~TemporaryFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }

    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

void writeLittle16(std::vector<uint8_t>& bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8U);
}

void writeLittle32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3] = static_cast<uint8_t>(value >> 24U);
}

void writeLittle64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
    writeLittle32(bytes, offset, static_cast<uint32_t>(value));
    writeLittle32(bytes, offset + 4, static_cast<uint32_t>(value >> 32U));
}

uint64_t readLittle64(std::span<const uint8_t> bytes, size_t offset) {
    uint64_t value = 0;
    for (unsigned int byte = 0; byte < 8; ++byte) {
        value |= static_cast<uint64_t>(bytes[offset + byte]) << (byte * 8U);
    }
    return value;
}

void appendLittle32(std::vector<uint8_t>& bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8U));
    bytes.push_back(static_cast<uint8_t>(value >> 16U));
    bytes.push_back(static_cast<uint8_t>(value >> 24U));
}

void appendLittle64(std::vector<uint8_t>& bytes, uint64_t value) {
    appendLittle32(bytes, static_cast<uint32_t>(value));
    appendLittle32(bytes, static_cast<uint32_t>(value >> 32U));
}

void appendFixedName(std::vector<uint8_t>& bytes, std::string_view name, size_t capacity) {
    const size_t start = bytes.size();
    bytes.resize(start + capacity, 0);
    std::copy_n(name.begin(), std::min(name.size(), capacity), bytes.begin() +
                                                               static_cast<std::ptrdiff_t>(start));
}

struct SectionSpec {
    std::string_view name;
    std::string_view segment;
    uint64_t address = 0;
    uint64_t size = 0;
    uint32_t fileOffset = 0;
    uint32_t flags = 0;
    uint32_t reserved1 = 0;
    uint32_t reserved2 = 0;
};

struct SegmentSpec {
    std::string_view name;
    uint64_t vmAddress = 0;
    uint64_t vmSize = 0;
    uint64_t fileOffset = 0;
    uint64_t fileSize = 0;
    int32_t protection = 3;
    std::vector<SectionSpec> sections;
};

void appendSegmentCommand(std::vector<uint8_t>& commands,
                          const SegmentSpec& segment) {
    const uint32_t commandSize =
        static_cast<uint32_t>(72 + segment.sections.size() * 80);
    appendLittle32(commands, 0x19);  // LC_SEGMENT_64
    appendLittle32(commands, commandSize);
    appendFixedName(commands, segment.name, 16);
    appendLittle64(commands, segment.vmAddress);
    appendLittle64(commands, segment.vmSize);
    appendLittle64(commands, segment.fileOffset);
    appendLittle64(commands, segment.fileSize);
    appendLittle32(commands, static_cast<uint32_t>(segment.protection));
    appendLittle32(commands, static_cast<uint32_t>(segment.protection));
    appendLittle32(commands, static_cast<uint32_t>(segment.sections.size()));
    appendLittle32(commands, 0);  // flags
    for (const auto& section : segment.sections) {
        appendFixedName(commands, section.name, 16);
        appendFixedName(commands, section.segment, 16);
        appendLittle64(commands, section.address);
        appendLittle64(commands, section.size);
        appendLittle32(commands, section.fileOffset);
        appendLittle32(commands, 0);  // alignment
        appendLittle32(commands, 0);  // relocation offset
        appendLittle32(commands, 0);  // relocation count
        appendLittle32(commands, section.flags);
        appendLittle32(commands, section.reserved1);
        appendLittle32(commands, section.reserved2);
        appendLittle32(commands, 0);  // reserved3
    }
}

void appendDylibCommand(std::vector<uint8_t>& commands, uint32_t command,
                        std::string_view name) {
    const size_t unaligned = 24 + name.size() + 1;
    const uint32_t commandSize = static_cast<uint32_t>((unaligned + 7U) & ~size_t{7});
    appendLittle32(commands, command);
    appendLittle32(commands, commandSize);
    appendLittle32(commands, 24);  // name offset
    appendLittle32(commands, 0);   // timestamp
    appendLittle32(commands, 0);   // current version
    appendLittle32(commands, 0);   // compatibility version
    const size_t nameStart = commands.size();
    commands.insert(commands.end(), name.begin(), name.end());
    commands.push_back(0);
    commands.resize(commands.size() + commandSize - 24 - (commands.size() - nameStart), 0);
}

struct SharedCacheFixture {
    std::vector<uint8_t> bytes;
    size_t textSegmentCommand = 0;
    size_t dataSegmentCommand = 0;
    size_t authSegmentCommand = 0;
    size_t linkeditSegmentCommand = 0;
    size_t symtabCommand = 0;
    size_t dysymtabCommand = 0;
};

constexpr uint64_t kTextBase = 0x100000000ULL;
constexpr uint64_t kDataConstBase = 0x140000000ULL;
constexpr uint64_t kDataBase = 0x150000000ULL;
constexpr uint64_t kAuthConstBase = 0x160000000ULL;
constexpr uint64_t kLinkeditBase = 0x1a0000000ULL;
constexpr uint32_t kFileSize = 0x5000;
constexpr uint32_t kSymtabOffset = 0x4000;
constexpr uint32_t kStringOffset = 0x4050;
constexpr uint32_t kIndirectOffset = 0x40d0;
constexpr uint32_t kStringSize = 0x80;
constexpr uint32_t kSymbolCount = 5;
constexpr uint32_t kIndirectCount = 7;

SharedCacheFixture makeSharedCacheFixture() {
    SharedCacheFixture fixture;
    std::vector<uint8_t> commands;
    const auto recordCommand = [&](size_t& out) { out = 32 + commands.size(); };

    SegmentSpec text;
    text.name = "__TEXT";
    text.vmAddress = kTextBase;
    text.vmSize = 0x1000;
    text.fileOffset = 0;
    text.fileSize = 0x1000;
    text.protection = 5;
    text.sections.push_back({"__auth_stubs", "__TEXT", kTextBase + 0x800, 0x20,
                             0x800, 0x80000408U, 0, 16});
    recordCommand(fixture.textSegmentCommand);
    appendSegmentCommand(commands, text);

    SegmentSpec dataConst;
    dataConst.name = "__DATA_CONST";
    dataConst.vmAddress = kDataConstBase;
    dataConst.vmSize = 0x1000;
    dataConst.fileOffset = 0x1000;
    dataConst.fileSize = 0x1000;
    dataConst.sections.push_back({"__got", "__DATA_CONST", kDataConstBase, 0x18,
                                  0x1000, 0, 2, 0});
    recordCommand(fixture.dataSegmentCommand);
    appendSegmentCommand(commands, dataConst);

    SegmentSpec authConst;
    authConst.name = "__AUTH_CONST";
    authConst.vmAddress = kAuthConstBase;
    authConst.vmSize = 0x1000;
    authConst.fileOffset = 0x2000;
    authConst.fileSize = 0x1000;
    authConst.sections.push_back({"__auth_got", "__AUTH_CONST", kAuthConstBase,
                                  0x10, 0x2000, 0, 5, 0});
    recordCommand(fixture.authSegmentCommand);
    appendSegmentCommand(commands, authConst);

    SegmentSpec data;
    data.name = "__DATA";
    data.vmAddress = kDataBase;
    data.vmSize = 0x1000;
    data.fileOffset = 0x3000;
    data.fileSize = 0x1000;
    appendSegmentCommand(commands, data);

    SegmentSpec linkedit;
    linkedit.name = "__LINKEDIT";
    linkedit.vmAddress = kLinkeditBase;
    linkedit.vmSize = 0x1000;
    linkedit.fileOffset = 0x4000;
    linkedit.fileSize = 0x1000;
    linkedit.protection = 1;
    recordCommand(fixture.linkeditSegmentCommand);
    appendSegmentCommand(commands, linkedit);

    appendDylibCommand(commands, 0xd, "@rpath/FakeCache.dylib");
    appendDylibCommand(commands, 0xc, "/usr/lib/libDepOne.dylib");
    appendDylibCommand(commands, 0x80000018, "/usr/lib/libDepTwo.dylib");

    // LC_DYLD_EXPORTS_TRIE with an empty range, matching extracted cache images.
    appendLittle32(commands, 0x80000033);
    appendLittle32(commands, 16);
    appendLittle32(commands, 0);
    appendLittle32(commands, 0);

    recordCommand(fixture.symtabCommand);
    appendLittle32(commands, 0x2);  // LC_SYMTAB
    appendLittle32(commands, 24);
    appendLittle32(commands, kSymtabOffset);
    appendLittle32(commands, kSymbolCount);
    appendLittle32(commands, kStringOffset);
    appendLittle32(commands, kStringSize);

    recordCommand(fixture.dysymtabCommand);
    appendLittle32(commands, 0xb);  // LC_DYSYMTAB
    appendLittle32(commands, 80);
    appendLittle32(commands, 0);  // ilocalsym
    appendLittle32(commands, 0);  // nlocalsym
    appendLittle32(commands, 0);  // iextdefsym
    appendLittle32(commands, 1);  // nextdefsym
    appendLittle32(commands, 1);  // iundefsym
    appendLittle32(commands, 4);  // nundefsym
    for (int field = 0; field < 6; ++field) appendLittle32(commands, 0);
    appendLittle32(commands, kIndirectOffset);
    appendLittle32(commands, kIndirectCount);
    for (int field = 0; field < 4; ++field) appendLittle32(commands, 0);

    fixture.bytes.assign(kFileSize, 0);
    writeLittle32(fixture.bytes, 0, 0xfeedfacfU);
    writeLittle32(fixture.bytes, 4, 0x0100000cU);
    writeLittle32(fixture.bytes, 8, 2U);
    writeLittle32(fixture.bytes, 12, 6U);  // MH_DYLIB
    writeLittle32(fixture.bytes, 16, 11U);  // ncmds
    writeLittle32(fixture.bytes, 20, static_cast<uint32_t>(commands.size()));
    writeLittle32(fixture.bytes, 24, 0);
    writeLittle32(fixture.bytes, 28, 0);
    std::copy(commands.begin(), commands.end(), fixture.bytes.begin() + 32);

    // Marker bytes in each segment so sparse lookups can be verified.
    std::fill(fixture.bytes.begin() + 0x600, fixture.bytes.begin() + 0x608, 0x11);
    std::fill(fixture.bytes.begin() + 0x1008, fixture.bytes.begin() + 0x1010, 0x22);
    writeLittle64(fixture.bytes, 0x1008, 0x1122334455667788ULL);
    std::fill(fixture.bytes.begin() + 0x3000, fixture.bytes.begin() + 0x3008, 0x33);
    std::fill(fixture.bytes.begin() + 0x4100, fixture.bytes.begin() + 0x4108, 0x44);

    // String table at kStringOffset.
    const std::array<std::string_view, 5> names = {
        "_exported_func", "_import_one", "_import_two", "_weak_import",
        "_missing_weak"};
    uint32_t stringCursor = 1;
    const auto placeString = [&](std::string_view value) {
        const uint32_t start = stringCursor;
        std::copy(value.begin(), value.end(),
                  fixture.bytes.begin() + kStringOffset + start);
        fixture.bytes[kStringOffset + start + value.size()] = 0;
        stringCursor += static_cast<uint32_t>(value.size() + 1);
        return start;
    };
    const std::array<uint32_t, 5> stringIndexes = {
        placeString(names[0]), placeString(names[1]), placeString(names[2]),
        placeString(names[3]), placeString(names[4])};
    require(stringCursor <= kStringSize, "fixture string table fits");

    const auto writeSymbol = [&](uint32_t index, uint32_t stringIndex,
                                 uint8_t type, uint8_t section, uint16_t desc,
                                 uint64_t value) {
        const size_t offset = kSymtabOffset + static_cast<size_t>(index) * 16;
        writeLittle32(fixture.bytes, offset, stringIndex);
        fixture.bytes[offset + 4] = type;
        fixture.bytes[offset + 5] = section;
        writeLittle16(fixture.bytes, offset + 6, desc);
        writeLittle64(fixture.bytes, offset + 8, value);
    };
    writeSymbol(0, stringIndexes[0], 0x0f, 4, 0, kDataBase + 0x100);
    writeSymbol(1, stringIndexes[1], 0x01, 0, 1U << 8U, 0);
    writeSymbol(2, stringIndexes[2], 0x01, 0, 1U << 8U, 0);
    writeSymbol(3, stringIndexes[3], 0x01, 0, 0x40U | (2U << 8U), 0);
    writeSymbol(4, stringIndexes[4], 0x01, 0, 0x40U | (2U << 8U), 0);

    const std::array<uint32_t, kIndirectCount> indirect = {
        1, 2, 1, 0x80000000U, 3, 2, 4};
    for (size_t index = 0; index < indirect.size(); ++index) {
        writeLittle32(fixture.bytes, kIndirectOffset + index * 4,
                      indirect[index]);
    }
    return fixture;
}

void testSparseMaterialization() {
    using namespace mosaic::loader;
    const auto fixture = makeSharedCacheFixture();
    TemporaryFile file(fixture.bytes);
    MachOLoader loader;

    ImageInfo info;
    auto status = loader.inspectImage(file.path().string(), info);
    require(static_cast<bool>(status), status.message.c_str());
    require(info.nonContiguousSegments, "fixture reports non-contiguous segments");
    require(info.sharedCacheExtracted,
            "fixture is recognized as shared-cache extracted");
    require(info.exports.size() == 1 && info.exports.front().name == "_exported_func",
            "external symbol table reconstructs exports when the trie is empty");
    require(info.exports.front().imageOffset == kDataBase + 0x100 - kTextBase,
            "reconstructed export preserves image-relative offset");
    require(info.importedSymbols.size() == 4,
            "undefined external symbols remain discoverable");

    MappedImage mapped;
    status = loader.materializeImage(file.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message.c_str());
    require(!mapped.isContiguous(), "sparse materialization is not contiguous");
    require(mapped.preferredBaseAddress() == kTextBase,
            "preferred base uses the lowest segment, not __PAGEZERO");
    require(mapped.virtualSpanSize() == kLinkeditBase + 0x1000 - kTextBase,
            "virtual span covers the non-contiguous segment layout");
    require(mapped.bytes().size() == 0x5000,
            "compact storage allocates only materialized segment bytes");
    require(!mapped.entryPointAddress().has_value(), "dylib has no entry point");

    require(mapped.offsetForVMAddress(kTextBase, 4) == 0, "__TEXT maps to offset 0");
    require(mapped.bytes()[*mapped.offsetForVMAddress(kTextBase + 0x600, 8)] == 0x11,
            "__TEXT bytes are materialized");
    require(mapped.offsetForVMAddress(kDataConstBase, 8) == 0x1000,
            "__DATA_CONST maps into compact storage");
    require(mapped.offsetForVMAddress(kDataBase, 8) == 0x2000,
            "__DATA maps into compact storage");
    require(mapped.offsetForVMAddress(kAuthConstBase, 8) == 0x3000,
            "__AUTH_CONST maps into compact storage");
    require(mapped.offsetForVMAddress(kLinkeditBase, 8) == 0x4000,
            "__LINKEDIT maps into compact storage");
    require(!mapped.offsetForVMAddress(0x120000000ULL, 1).has_value(),
            "virtual-address gap is not materialized");
    require(!mapped.offsetForVMAddress(kDataConstBase + 0x1000, 1).has_value(),
            "address past a segment end is rejected");
    require(!mapped.offsetForVMAddress(kDataConstBase, 0x2000).has_value(),
            "range crossing a segment end is rejected");

    require(mapped.runtimeAddressForVMAddress(kAuthConstBase) == kAuthConstBase,
            "runtime address preserves sparse VM layout at preferred base");
    constexpr uint64_t kSlide = 0x400000;
    MappedImage slid;
    status = loader.materializeImage(file.path().string(), kTextBase + kSlide, slid);
    require(static_cast<bool>(status), status.message.c_str());
    require(slid.slide() == kSlide, "explicit load address records the slide");
    require(slid.runtimeAddressForVMAddress(kAuthConstBase) ==
                kAuthConstBase + kSlide,
            "runtime address follows the slide across a sparse gap");
    require(slid.offsetForRuntimeAddress(kAuthConstBase + kSlide, 8) == 0x3000,
            "runtime address translates back to compact storage");
    require(slid.offsetForFileOffset(0x2000, 8) == 0x3000,
            "file offsets translate through segment metadata");
    require(slid.runtimeAddressForFileOffset(0x2000) == kAuthConstBase + kSlide,
            "runtime file-offset translation is consistent for sparse images");
    require(!slid.offsetForFileOffset(0xff8, 16).has_value(),
            "file range crossing a segment boundary is rejected");
    require(slid.bytes()[0x4100] == 0x44,
            "__LINKEDIT file bytes are compactly materialized");

    // Copies retain sparse metadata and storage.
    MappedImage copy = mapped;
    require(!copy.isContiguous() &&
                copy.offsetForVMAddress(kDataBase, 8) == 0x2000,
            "copy preserves sparse layout metadata");
}

void testSharedCacheImports() {
    using namespace mosaic::loader;
    const auto fixture = makeSharedCacheFixture();
    TemporaryFile file(fixture.bytes);
    MachOLoader loader;
    MappedImage mapped;
    auto status = loader.materializeImage(file.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message.c_str());

    std::vector<ImportedSymbol> observed;
    SharedCacheImports decoder;
    ChainedFixupsInfo fixups;
    status = decoder.apply(
        file.path().string(), mapped,
        [&](const ImportedSymbol& imported) -> std::optional<uint64_t> {
            observed.push_back(imported);
            if (imported.name == "_import_one") return 0x200000001ULL;
            if (imported.name == "_import_two") return 0x200000002ULL;
            return std::nullopt;
        },
        fixups);
    require(static_cast<bool>(status), status.message.c_str());
    require(fixups.present && !fixups.applied,
            "shared-cache import decode never claims full relocation");
    require(fixups.encoding == FixupEncoding::SharedCacheImports,
            "shared-cache import encoding is identified");
    require(fixups.imports.size() == 4 && observed.size() == 4,
            "every undefined external symbol is resolved once");
    const auto& importOne = fixups.imports[0];
    const auto& importTwo = fixups.imports[1];
    const auto& weakImport = fixups.imports[2];
    const auto& missingWeak = fixups.imports[3];
    require(importOne.name == "_import_one" && importOne.libraryOrdinal == 1 &&
                !importOne.weakImport,
            "strong import keeps its library ordinal");
    require(importTwo.name == "_import_two" && importTwo.libraryOrdinal == 1,
            "second strong import is decoded");
    require(weakImport.name == "_weak_import" && weakImport.libraryOrdinal == 2 &&
                weakImport.weakImport,
            "weak undefined symbol preserves N_WEAK_REF and ordinal");
    require(missingWeak.name == "_missing_weak" && missingWeak.weakImport,
            "unresolved weak imports are retained in the import table");
    require(fixups.rebaseCount() == 0 && fixups.bindCount() == 4,
            "symbol-backed pointer slots produce bind records");

    const auto gotOffset = mapped.offsetForVMAddress(kDataConstBase, 8);
    const auto authOffset = mapped.offsetForVMAddress(kAuthConstBase, 8);
    require(gotOffset.has_value() && authOffset.has_value(),
            "bind slot sections are materialized");
    require(readLittle64(mapped.bytes(), *gotOffset) == 0x200000001ULL,
            "non-lazy GOT slot receives the resolved import");
    require(readLittle64(mapped.bytes(), *gotOffset + 8) == 0x1122334455667788ULL,
            "INDIRECT_SYMBOL_LOCAL slot is not overwritten");
    require(readLittle64(mapped.bytes(), *gotOffset + 16) == 0,
            "unresolved weak slot binds to null");
    require(readLittle64(mapped.bytes(), *authOffset) == 0x200000002ULL,
            "auth GOT slot receives the resolved import");
    require(readLittle64(mapped.bytes(), *authOffset + 8) == 0,
            "missing weak auth GOT slot binds to null");
    require(fixups.fixups[0].preferredLocation == kDataConstBase &&
                fixups.fixups[0].runtimeLocation == kDataConstBase,
            "bind record records the preferred slot location");
    require(fixups.fixups[0].relocatedValue == 0x200000001ULL,
            "bind record records the relocated value");

    // A missing strong import fails, and failed application leaves slots untouched.
    auto beforeFailure = makeSharedCacheFixture();
    TemporaryFile failureFile(beforeFailure.bytes);
    MappedImage failing;
    status = loader.materializeImage(failureFile.path().string(), 0, failing);
    require(static_cast<bool>(status), status.message.c_str());
    ChainedFixupsInfo failed;
    status = decoder.apply(
        failureFile.path().string(), failing,
        [](const ImportedSymbol& imported) -> std::optional<uint64_t> {
            if (imported.name == "_import_one") return 0x200000001ULL;
            return std::nullopt;
        },
        failed);
    require(!status && status.code == mosaic::core::StatusCode::NotFound,
            "unresolved strong shared-cache import fails closed");
    require(readLittle64(failing.bytes(), *gotOffset) == 0,
            "failed import application does not partially mutate pointers");
}

void testMalformedInputs() {
    using namespace mosaic::loader;
    MachOLoader loader;
    SharedCacheImports decoder;

    // Overlapping segments are rejected during materialization.
    {
        auto fixture = makeSharedCacheFixture();
        writeLittle64(fixture.bytes, fixture.dataSegmentCommand + 24, kTextBase);
        TemporaryFile file(fixture.bytes);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "overlapping sparse segments are rejected");
    }
    // fileSize greater than virtualSize is rejected.
    {
        auto fixture = makeSharedCacheFixture();
        writeLittle64(fixture.bytes, fixture.dataSegmentCommand + 32, 0x800);
        TemporaryFile file(fixture.bytes);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "segment file size larger than virtual size is rejected");
    }
    // Virtual address overflow is rejected.
    {
        auto fixture = makeSharedCacheFixture();
        writeLittle64(fixture.bytes, fixture.dataSegmentCommand + 24,
                      0xfffffffffffff000ULL);
        writeLittle64(fixture.bytes, fixture.dataSegmentCommand + 32, 0x2000);
        TemporaryFile file(fixture.bytes);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "sparse segment virtual range overflow is rejected");
    }
    // Excessive materialized segment bytes are rejected before allocation.
    {
        auto fixture = makeSharedCacheFixture();
        writeLittle64(fixture.bytes, fixture.linkeditSegmentCommand + 32,
                      0x50000000ULL);
        TemporaryFile file(fixture.bytes);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(!status && status.code == mosaic::core::StatusCode::Unsupported,
                "oversized materialized segment payload is rejected");
    }
    // Indirect symbol table range outside the slice is rejected at inspection.
    {
        auto fixture = makeSharedCacheFixture();
        writeLittle32(fixture.bytes, fixture.dysymtabCommand + 56, 0x4ff0);
        TemporaryFile file(fixture.bytes);
        ImageInfo info;
        auto status = loader.inspectImage(file.path().string(), info);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "out-of-bounds indirect symbol table is rejected");
    }
    // Undefined symbol range outside the symbol table is rejected at inspection.
    {
        auto fixture = makeSharedCacheFixture();
        writeLittle32(fixture.bytes, fixture.dysymtabCommand + 28, 0xff);
        TemporaryFile file(fixture.bytes);
        ImageInfo info;
        auto status = loader.inspectImage(file.path().string(), info);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "out-of-bounds undefined symbol range is rejected");
    }
    // Undefined symbol name index outside the string table is rejected.
    {
        auto fixture = makeSharedCacheFixture();
        writeLittle32(fixture.bytes, kSymtabOffset + 16, kStringSize + 8);
        TemporaryFile file(fixture.bytes);
        ImageInfo info;
        auto status = loader.inspectImage(file.path().string(), info);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "undefined symbol string index outside the string table is rejected");
    }
    // Indirect symbol table entry referencing an out-of-range symbol is rejected
    // by the import decoder without mutating the image.
    {
        auto fixture = makeSharedCacheFixture();
        writeLittle32(fixture.bytes, kIndirectOffset, 9999);
        TemporaryFile file(fixture.bytes);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(static_cast<bool>(status), status.message.c_str());
        ChainedFixupsInfo fixups;
        status = decoder.apply(
            file.path().string(), mapped,
            [](const ImportedSymbol&) -> std::optional<uint64_t> {
                return 0x200000001ULL;
            },
            fixups);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "out-of-range indirect symbol index is rejected");
    }
    // Section reserved1 exceeding the indirect table is rejected.
    {
        auto fixture = makeSharedCacheFixture();
        writeLittle32(fixture.bytes, fixture.dataSegmentCommand + 72 + 68,
                      0xffff);
        TemporaryFile file(fixture.bytes);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(static_cast<bool>(status), status.message.c_str());
        ChainedFixupsInfo fixups;
        status = decoder.apply(
            file.path().string(), mapped,
            [](const ImportedSymbol&) -> std::optional<uint64_t> {
                return 0x200000001ULL;
            },
            fixups);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "section indirect-symbol index outside the indirect table is rejected");
    }
}

// --- Shared-cache relocation sidecar tests --------------------------------

constexpr uint64_t kRelocValueAdd = 0x180000000ULL;
constexpr uint64_t kRelocTextBase = 0x180000000ULL;
constexpr uint64_t kRelocDataConstBase = 0x1e0000000ULL;
constexpr uint64_t kRelocDataBase = 0x1e1000000ULL;
constexpr uint64_t kRelocAuthConstBase = 0x1f0000000ULL;
constexpr uint64_t kRelocLinkeditBase = 0x1ff000000ULL;
constexpr uint32_t kRelocFileSize = 0x11000;
constexpr uint32_t kRelocSymtabOffset = 0xd400;
constexpr uint32_t kRelocStringOffset = 0xd450;
constexpr uint32_t kRelocIndirectOffset = 0xd4d0;
constexpr uint32_t kRelocSymbolCount = 5;
constexpr uint32_t kRelocStringSize = 0x80;
constexpr uint64_t kRelocOtherGuestTarget = 0x1d0000050ULL;
constexpr uint64_t kRelocUnloadedTarget = 0x1d1000070ULL;
constexpr uint64_t kRelocStringTarget = 0x1fb000020ULL;
constexpr uint64_t kRelocObjcStubPoolSlot = 0x1ee100000ULL;

struct RelocatableFixture {
    std::vector<uint8_t> image;
    std::vector<uint8_t> sidecar;
};

void writeRelocAdrpAdd(std::vector<uint8_t>& bytes, size_t offset, uint64_t pc,
                       uint64_t target) {
    const int64_t pageDelta =
        static_cast<int64_t>(target / 4096) - static_cast<int64_t>(pc / 4096);
    require(pageDelta >= -(1 << 20) && pageDelta <= ((1 << 20) - 1),
            "test ADRP target is in range");
    const uint32_t pageBits = static_cast<uint32_t>(pageDelta) & 0x1fffffU;
    const uint32_t adrp = 0x90000000U | ((pageBits & 3U) << 29U) |
                          (((pageBits >> 2U) & 0x7ffffU) << 5U) | 17U;
    const uint32_t add = 0x91000000U |
                         (static_cast<uint32_t>(target & 0xfffU) << 10U) |
                         (17U << 5U) | 17U;
    writeLittle32(bytes, offset, adrp);
    writeLittle32(bytes, offset + 4, add);
}

void writeRelocPointer(std::vector<uint8_t>& bytes, size_t fileOffset,
                       uint64_t targetPreferred, bool authenticated,
                       uint16_t diversity, bool addressDiversity,
                       bool keyIsData, uint8_t high8, uint16_t nextSteps) {
    require(targetPreferred >= kRelocValueAdd, "test pointer target is above cache base");
    uint64_t raw = (targetPreferred - kRelocValueAdd) & 0x3ffffffffULL;
    if (authenticated) {
        raw |= static_cast<uint64_t>(diversity) << 34U;
        raw |= static_cast<uint64_t>(addressDiversity ? 1U : 0U) << 50U;
        raw |= static_cast<uint64_t>(keyIsData ? 1U : 0U) << 51U;
        raw |= 1ULL << 63U;
    } else {
        raw |= static_cast<uint64_t>(high8) << 34U;
    }
    raw |= static_cast<uint64_t>(nextSteps & 0x7ffU) << 52U;
    writeLittle64(bytes, fileOffset, raw);
}

mosaic::core::Status decodeRelocAdrpAdd(std::span<const uint8_t> bytes, size_t offset,
                                        uint64_t pc, uint64_t& target) {
    const uint32_t adrp = static_cast<uint32_t>(bytes[offset]) |
                          (static_cast<uint32_t>(bytes[offset + 1]) << 8U) |
                          (static_cast<uint32_t>(bytes[offset + 2]) << 16U) |
                          (static_cast<uint32_t>(bytes[offset + 3]) << 24U);
    const uint32_t add = static_cast<uint32_t>(bytes[offset + 4]) |
                         (static_cast<uint32_t>(bytes[offset + 5]) << 8U) |
                         (static_cast<uint32_t>(bytes[offset + 6]) << 16U) |
                         (static_cast<uint32_t>(bytes[offset + 7]) << 24U);
    if ((adrp & 0x9f00001fU) != 0x90000011U ||
        (add & 0xffc003ffU) != 0x91000231U) {
        return mosaic::core::Status::error(mosaic::core::StatusCode::InvalidFormat,
                                           "stub instruction pair is not ADRP/ADD x17");
    }
    int32_t pageDelta = static_cast<int32_t>((((adrp >> 5U) & 0x7ffffU) << 2U) |
                                             ((adrp >> 29U) & 3U));
    if ((pageDelta & (1 << 20)) != 0) pageDelta -= (1 << 21);
    const uint64_t page = (pc & ~uint64_t{0xfff}) +
                          static_cast<uint64_t>(static_cast<int64_t>(pageDelta) * 4096);
    const uint32_t imm12 = (add >> 10U) & 0xfffU;
    target = page + imm12;
    return mosaic::core::Status::ok();
}

RelocatableFixture makeRelocatableFixture() {
    RelocatableFixture fixture;
    std::vector<uint8_t> commands;
    const auto recordCommand = [&](size_t& out) { out = 32 + commands.size(); };
    size_t textCommand = 0;
    size_t dataConstCommand = 0;
    size_t authConstCommand = 0;
    size_t dataCommand = 0;
    size_t linkeditCommand = 0;

    SegmentSpec text;
    text.name = "__TEXT";
    text.vmAddress = kRelocTextBase;
    text.vmSize = 0x4000;
    text.fileOffset = 0;
    text.fileSize = 0x4000;
    text.protection = 5;
    text.sections.push_back({"__auth_stubs", "__TEXT", kRelocTextBase + 0x800,
                             0x20, 0x800, 0x80000408U, 0, 16});
    text.sections.push_back({"__objc_stubs", "__TEXT", kRelocTextBase + 0x900,
                             0x20, 0x900, 0x80000400U, 0, 0});
    recordCommand(textCommand);
    appendSegmentCommand(commands, text);

    SegmentSpec dataConst;
    dataConst.name = "__DATA_CONST";
    dataConst.vmAddress = kRelocDataConstBase;
    dataConst.vmSize = 0x4000;
    dataConst.fileOffset = 0x4000;
    dataConst.fileSize = 0x4000;
    dataConst.sections.push_back({"__got", "__DATA_CONST", kRelocDataConstBase,
                                  0x18, 0x4000, 0, 2, 0});
    dataConst.sections.push_back({"__const", "__DATA_CONST",
                                  kRelocDataConstBase + 0x100, 0x30, 0x4100,
                                  0, 0, 0});
    recordCommand(dataConstCommand);
    appendSegmentCommand(commands, dataConst);

    SegmentSpec authConst;
    authConst.name = "__AUTH_CONST";
    authConst.vmAddress = kRelocAuthConstBase;
    authConst.vmSize = 0x4000;
    authConst.fileOffset = 0x8000;
    authConst.fileSize = 0x4000;
    authConst.sections.push_back({"__auth_got", "__AUTH_CONST",
                                  kRelocAuthConstBase, 0x10, 0x8000, 0, 5, 0});
    recordCommand(authConstCommand);
    appendSegmentCommand(commands, authConst);

    SegmentSpec data;
    data.name = "__DATA";
    data.vmAddress = kRelocDataBase;
    data.vmSize = 0x1000;
    data.fileOffset = 0xc000;
    data.fileSize = 0x1000;
    data.sections.push_back({"__data", "__DATA", kRelocDataBase, 0x200, 0xc000,
                             0, 0, 0});
    recordCommand(dataCommand);
    appendSegmentCommand(commands, data);

    SegmentSpec linkedit;
    linkedit.name = "__LINKEDIT";
    linkedit.vmAddress = kRelocLinkeditBase;
    linkedit.vmSize = 0x4000;
    linkedit.fileOffset = 0xd000;
    linkedit.fileSize = 0x4000;
    linkedit.protection = 1;
    recordCommand(linkeditCommand);
    appendSegmentCommand(commands, linkedit);

    appendDylibCommand(commands, 0xd, "@rpath/FakeCache.dylib");
    appendDylibCommand(commands, 0xc, "/usr/lib/libDepOne.dylib");
    appendDylibCommand(commands, 0x80000018, "/usr/lib/libDepTwo.dylib");

    appendLittle32(commands, 0x80000033);
    appendLittle32(commands, 16);
    appendLittle32(commands, 0);
    appendLittle32(commands, 0);

    appendLittle32(commands, 0x2);
    appendLittle32(commands, 24);
    appendLittle32(commands, kRelocSymtabOffset);
    appendLittle32(commands, kRelocSymbolCount);
    appendLittle32(commands, kRelocStringOffset);
    appendLittle32(commands, kRelocStringSize);

    appendLittle32(commands, 0xb);
    appendLittle32(commands, 80);
    appendLittle32(commands, 0);
    appendLittle32(commands, 0);
    appendLittle32(commands, 0);
    appendLittle32(commands, 1);
    appendLittle32(commands, 1);
    appendLittle32(commands, 4);
    for (int field = 0; field < 6; ++field) appendLittle32(commands, 0);
    appendLittle32(commands, kRelocIndirectOffset);
    appendLittle32(commands, 7);
    for (int field = 0; field < 4; ++field) appendLittle32(commands, 0);

    fixture.image.assign(kRelocFileSize, 0);
    writeLittle32(fixture.image, 0, 0xfeedfacfU);
    writeLittle32(fixture.image, 4, 0x0100000cU);
    writeLittle32(fixture.image, 8, 2U);
    writeLittle32(fixture.image, 12, 6U);
    writeLittle32(fixture.image, 16, 11U);
    writeLittle32(fixture.image, 20, static_cast<uint32_t>(commands.size()));
    writeLittle32(fixture.image, 24, 0);
    writeLittle32(fixture.image, 28, 0);
    std::copy(commands.begin(), commands.end(), fixture.image.begin() + 32);
    (void)textCommand;
    (void)dataConstCommand;
    (void)authConstCommand;
    (void)dataCommand;
    (void)linkeditCommand;

    // __auth_stubs: two arm64e auth stubs currently pointing at stale external slots.
    for (uint32_t stub = 0; stub < 2; ++stub) {
        const size_t offset = 0x800 + stub * 16;
        writeRelocAdrpAdd(fixture.image, offset, kRelocTextBase + offset,
                          0x1ee200000ULL + stub * 8);
        writeLittle32(fixture.image, offset + 8, 0xf9400230U);
        writeLittle32(fixture.image, offset + 12, 0xd71f0a11U);
    }
    // __objc_stubs: one 32-byte selector-load + pooled objc_msgSend stub.
    writeLittle32(fixture.image, 0x900, 0x90000001U);
    writeLittle32(fixture.image, 0x904, 0xf9411821U);
    writeRelocAdrpAdd(fixture.image, 0x908, kRelocTextBase + 0x908,
                      kRelocObjcStubPoolSlot);
    writeLittle32(fixture.image, 0x910, 0xf9400230U);
    writeLittle32(fixture.image, 0x914, 0xd71f0a11U);
    writeLittle32(fixture.image, 0x918, 0xd4200020U);
    writeLittle32(fixture.image, 0x91c, 0xd4200020U);

    // __DATA_CONST.__got sentinels; slot0 and slot2 are imported, slot1 local.
    writeLittle64(fixture.image, 0x4000, 0xaaaaaaaaaaaaaaaaULL);
    writeLittle64(fixture.image, 0x4008, 0x1122334455667788ULL);
    writeLittle64(fixture.image, 0x4010, 0xbbbbbbbbbbbbbbbbULL);

    // Interior page chain in __DATA_CONST.__const (page offset 0x100..0x128).
    writeRelocPointer(fixture.image, 0x4100, kRelocDataBase + 0x180, false, 0,
                      false, false, 0, 1);
    writeRelocPointer(fixture.image, 0x4108, kRelocTextBase + 0x400, true, 0x1234,
                      true, true, 0, 1);
    writeRelocPointer(fixture.image, 0x4110, kRelocDataBase + 0x200, false, 0,
                      false, false, 0x80, 1);
    writeRelocPointer(fixture.image, 0x4118, kRelocOtherGuestTarget, false, 0,
                      false, false, 0, 1);
    writeRelocPointer(fixture.image, 0x4120, kRelocUnloadedTarget, false, 0,
                      false, false, 0, 1);
    writeRelocPointer(fixture.image, 0x4128, kRelocStringTarget, false, 0, false,
                      false, 0, 0);

    // Explicit boundary page slot in __DATA (page offset 0x100).
    writeRelocPointer(fixture.image, 0xc100, kRelocTextBase + 0x420, true, 0x5678,
                      false, false, 0, 0);

    // Symbols: defined 0; undefined imports 1..4.
    const std::array<std::string_view, 5> names = {
        "_exported_func", "_import_one", "_import_two", "_weak_import",
        "_missing_weak"};
    uint32_t stringCursor = 1;
    const auto placeString = [&](std::string_view value) {
        const uint32_t start = stringCursor;
        std::copy(value.begin(), value.end(),
                  fixture.image.begin() + kRelocStringOffset + start);
        fixture.image[kRelocStringOffset + start + value.size()] = 0;
        stringCursor += static_cast<uint32_t>(value.size() + 1);
        return start;
    };
    std::array<uint32_t, 5> stringIndexes{};
    for (size_t index = 0; index < names.size(); ++index) {
        stringIndexes[index] = placeString(names[index]);
    }
    require(stringCursor <= kRelocStringSize, "test string table fits");
    const auto writeSymbol = [&](uint32_t index, uint32_t stringIndex,
                                 uint8_t type, uint8_t section, uint16_t desc,
                                 uint64_t value) {
        const size_t offset = kRelocSymtabOffset + static_cast<size_t>(index) * 16;
        writeLittle32(fixture.image, offset, stringIndex);
        fixture.image[offset + 4] = type;
        fixture.image[offset + 5] = section;
        writeLittle16(fixture.image, offset + 6, desc);
        writeLittle64(fixture.image, offset + 8, value);
    };
    writeSymbol(0, stringIndexes[0], 0x0f, 1, 0, kRelocDataBase + 0x100);
    writeSymbol(1, stringIndexes[1], 0x01, 0, 1U << 8U, 0);
    writeSymbol(2, stringIndexes[2], 0x01, 0, 1U << 8U, 0);
    writeSymbol(3, stringIndexes[3], 0x01, 0, 0x40U | (2U << 8U), 0);
    writeSymbol(4, stringIndexes[4], 0x01, 0, 0x40U | (2U << 8U), 0);
    const std::array<uint32_t, 7> indirect = {
        1, 2, 1, 0x80000000U, 3, 2, 4};
    for (size_t index = 0; index < indirect.size(); ++index) {
        writeLittle32(fixture.image, kRelocIndirectOffset + index * 4,
                      indirect[index]);
    }

    // Sidecar metadata matching the fixture above.
    constexpr uint32_t kPageSize = 0x4000;
    const std::string_view blobText = "selectorOne";
    std::vector<uint8_t> blob(blobText.begin(), blobText.end());
    blob.push_back(0);

    std::vector<uint8_t> pool;
    const auto addPoolString = [&](std::string_view text) -> uint32_t {
        const uint32_t offset = static_cast<uint32_t>(pool.size());
        pool.insert(pool.end(), text.begin(), text.end());
        pool.push_back(0);
        return offset;
    };
    const uint32_t otherLibrary = addPoolString("@rpath/OtherGuest.dylib");
    const uint32_t otherSymbol = addPoolString("_other_symbol");
    const uint32_t depOneLibrary = addPoolString("/usr/lib/libDepOne.dylib");
    const uint32_t depSymbol = addPoolString("_dep_symbol");
    const uint32_t depTwoLibrary = addPoolString("/usr/lib/libDepTwo.dylib");
    const uint32_t objcMsgSend = addPoolString("_objc_msgSend");

    struct PageSpec {
        uint64_t pageVA;
        uint16_t pageStart;
        uint16_t flags;
        uint32_t slotIndex;
        uint32_t slotCount;
    };
    const std::array<PageSpec, 2> pages = {{
        {kRelocDataConstBase, 0x100, 0, 0, 0},
        {kRelocDataBase, 0x100, 1, 0, 1},
    }};
    const std::array<uint16_t, 1> explicitOffsets = {0x100};
    struct StringTargetSpec {
        uint64_t targetVA;
        uint32_t blobOffset;
        uint32_t blobSize;
    };
    const std::array<StringTargetSpec, 1> stringTargets = {{
        {kRelocStringTarget, 0, static_cast<uint32_t>(blob.size())},
    }};
    struct SymbolSpec {
        uint64_t address;
        int64_t addend;
        uint32_t libraryOffset;
        uint32_t symbolOffset;
    };
    const std::array<SymbolSpec, 2> crossTargets = {{
        {kRelocOtherGuestTarget, 0, otherLibrary, otherSymbol},
        {kRelocUnloadedTarget, 16, depOneLibrary, depSymbol},
    }};
    const std::array<SymbolSpec, 1> stubSlots = {{
        {kRelocObjcStubPoolSlot, 0, depTwoLibrary, objcMsgSend},
    }};

    const auto align8 = [](uint64_t value) { return (value + 7U) & ~uint64_t{7}; };
    constexpr uint32_t kHeaderSize = 124;
    const uint64_t pagesOffset = kHeaderSize;
    const uint64_t explicitOffset = align8(pagesOffset + pages.size() * 24U);
    const uint64_t stringTargetsOffset =
        align8(explicitOffset + explicitOffsets.size() * 2U);
    const uint64_t crossTargetsOffset =
        align8(stringTargetsOffset + stringTargets.size() * 16U);
    const uint64_t stubSlotsOffset =
        align8(crossTargetsOffset + crossTargets.size() * 24U);
    const uint64_t blobOffset = align8(stubSlotsOffset + stubSlots.size() * 24U);
    const uint64_t stringPoolOffset = align8(blobOffset + blob.size());
    const uint64_t fileSize = align8(stringPoolOffset + pool.size());
    fixture.sidecar.assign(static_cast<size_t>(fileSize), 0);
    std::memcpy(fixture.sidecar.data(), "MOSCSC1\0", 8);
    const auto put32 = [&](uint64_t offset, uint32_t value) {
        writeLittle32(fixture.sidecar, static_cast<size_t>(offset), value);
    };
    const auto put64 = [&](uint64_t offset, uint64_t value) {
        writeLittle64(fixture.sidecar, static_cast<size_t>(offset), value);
    };
    put32(8, 1);
    put32(12, kHeaderSize);
    put32(16, kPageSize);
    put32(20, static_cast<uint32_t>(pages.size()));
    put32(24, static_cast<uint32_t>(explicitOffsets.size()));
    put32(28, static_cast<uint32_t>(stringTargets.size()));
    put32(32, static_cast<uint32_t>(crossTargets.size()));
    put32(36, static_cast<uint32_t>(stubSlots.size()));
    put32(40, static_cast<uint32_t>(blob.size()));
    put32(44, static_cast<uint32_t>(pool.size()));
    put32(48, 0);
    put64(52, kRelocValueAdd);
    put64(60, pagesOffset);
    put64(68, explicitOffset);
    put64(76, stringTargetsOffset);
    put64(84, crossTargetsOffset);
    put64(92, stubSlotsOffset);
    put64(100, blobOffset);
    put64(108, stringPoolOffset);
    put64(116, fileSize);
    for (size_t index = 0; index < pages.size(); ++index) {
        const size_t offset = static_cast<size_t>(pagesOffset + index * 24U);
        put64(offset, pages[index].pageVA);
        writeLittle16(fixture.sidecar, offset + 8, pages[index].pageStart);
        writeLittle16(fixture.sidecar, offset + 10, pages[index].flags);
        put32(offset + 12, pages[index].slotIndex);
        put32(offset + 16, pages[index].slotCount);
        put32(offset + 20, 0);
    }
    for (size_t index = 0; index < explicitOffsets.size(); ++index) {
        writeLittle16(fixture.sidecar,
                      static_cast<size_t>(explicitOffset + index * 2U),
                      explicitOffsets[index]);
    }
    for (size_t index = 0; index < stringTargets.size(); ++index) {
        const size_t offset = static_cast<size_t>(stringTargetsOffset + index * 16U);
        put64(offset, stringTargets[index].targetVA);
        put32(offset + 8, stringTargets[index].blobOffset);
        put32(offset + 12, stringTargets[index].blobSize);
    }
    const auto putSymbols = [&](uint64_t tableOffset,
                                const auto& symbols) {
        for (size_t index = 0; index < symbols.size(); ++index) {
            const size_t offset = static_cast<size_t>(tableOffset + index * 24U);
            put64(offset, symbols[index].address);
            put64(offset + 8, static_cast<uint64_t>(symbols[index].addend));
            put32(offset + 16, symbols[index].libraryOffset);
            put32(offset + 20, symbols[index].symbolOffset);
        }
    };
    putSymbols(crossTargetsOffset, crossTargets);
    putSymbols(stubSlotsOffset, stubSlots);
    std::copy(blob.begin(), blob.end(),
              fixture.sidecar.begin() + static_cast<std::ptrdiff_t>(blobOffset));
    std::copy(pool.begin(), pool.end(),
              fixture.sidecar.begin() + static_cast<std::ptrdiff_t>(stringPoolOffset));
    return fixture;
}

class SiblingCleanup {
public:
    explicit SiblingCleanup(std::filesystem::path path) : path_(std::move(path)) {}
    ~SiblingCleanup() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    SiblingCleanup(const SiblingCleanup&) = delete;
    SiblingCleanup& operator=(const SiblingCleanup&) = delete;

private:
    std::filesystem::path path_;
};

void writeSidecarBytes(const std::filesystem::path& path,
                       std::span<const uint8_t> bytes) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(stream), "sidecar fixture writes to disk");
}

void testSharedCacheRelocation() {
    using namespace mosaic::loader;
    auto fixture = makeRelocatableFixture();
    TemporaryFile file(fixture.image);
    const std::filesystem::path sidecarPath =
        std::string(file.path().string()) + ".mosaic-slideinfo";
    SiblingCleanup cleanup(sidecarPath);
    writeSidecarBytes(sidecarPath, fixture.sidecar);

    MachOLoader loader;
    MappedImage mapped;
    auto status = loader.materializeImage(file.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message.c_str());
    require(mapped.info().sharedCacheExtracted,
            "relocatable fixture is recognized as shared-cache extracted");

    std::vector<std::string> resolverSymbols;
    auto resolver = [&](const ImportedSymbol& imported) -> std::optional<uint64_t> {
        resolverSymbols.push_back(imported.name);
        if (imported.name == "_import_one") return 0x200000001ULL;
        if (imported.name == "_import_two") return 0x200000002ULL;
        if (imported.name == "_weak_import" ||
            imported.name == "_missing_weak") {
            return std::nullopt;
        }
        if (imported.name == "_dep_symbol") {
            require(imported.libraryOrdinal == 1,
                    "cross-image import keeps its matching dependency ordinal");
            require(imported.addend == 16,
                    "cross-image import preserves its addend");
            return 0x55550000ULL;
        }
        if (imported.name == "_objc_msgSend") {
            require(imported.libraryOrdinal == 2,
                    "objc stub import uses its matching dependency ordinal");
            return 0x66660000ULL;
        }
        return std::nullopt;
    };
    bool guestLookupUsed = false;
    SharedCacheGuestImageResolver guestResolver =
        [&](std::string_view library,
            uint64_t preferredAddress) -> std::optional<uint64_t> {
        if (library == "@rpath/OtherGuest.dylib" &&
            preferredAddress == kRelocOtherGuestTarget) {
            guestLookupUsed = true;
            return 0x7777000050ULL;
        }
        return std::nullopt;
    };
    AuthenticatedPointerSigner signer =
        [](uint64_t target, const FixupRecord&) -> std::optional<uint64_t> {
        return target;
    };

    SharedCacheRelocation relocation;
    ChainedFixupsInfo fixups;
    status = relocation.apply(file.path().string(), mapped, resolver, fixups,
                              signer, guestResolver);
    require(static_cast<bool>(status), status.message.c_str());
    require(fixups.applied && fixups.encoding == FixupEncoding::SharedCacheRelocation,
            "full shared-cache relocation reports applied state");
    require(guestLookupUsed,
            "loaded shared-cache guest image resolves cross-image pointers directly");

    const auto slotValue = [&](uint64_t preferredAddress) {
        const auto offset = mapped.offsetForVMAddress(preferredAddress, 8);
        require(offset.has_value(), "relocated slot is materialized");
        return readLittle64(mapped.bytes(), *offset);
    };
    require(slotValue(kRelocDataConstBase + 0x100) == kRelocDataBase + 0x180,
            "local shared-cache rebase uses the guest runtime address");
    require(slotValue(kRelocDataConstBase + 0x108) == kRelocTextBase + 0x400,
            "authenticated shared-cache rebase uses the unsigned-PAC target");
    require(slotValue(kRelocDataConstBase + 0x110) ==
                (0x8000000000000000ULL | (kRelocDataBase + 0x200)),
            "shared-cache rebase preserves the high8 pointer tag");
    require(slotValue(kRelocDataConstBase + 0x118) == 0x7777000050ULL,
            "cross-image pointer rebases into the loaded guest image");
    require(slotValue(kRelocDataConstBase + 0x120) == 0x55550010ULL,
            "symbol-binding cross-image pointer resolves through the provider");
    const uint64_t stringPointer = slotValue(kRelocDataConstBase + 0x128);
    const auto stringOffset = mapped.offsetForRuntimeAddress(stringPointer, 12);
    require(stringOffset.has_value(), "selector pointer targets the synthetic blob");
    require(std::memcmp(mapped.bytes().data() + *stringOffset, "selectorOne", 12) == 0,
            "synthetic selector blob contains the referenced string");

    require(slotValue(kRelocDataBase + 0x100) == kRelocTextBase + 0x420,
            "explicit boundary page slot is relocated");
    require(slotValue(kRelocDataConstBase) == 0x200000001ULL,
            "__got strong import binds through the resolver");
    require(slotValue(kRelocDataConstBase + 8) == 0x1122334455667788ULL,
            "__got local slot is left to its local pointer value");
    require(slotValue(kRelocDataConstBase + 16) == 0,
            "__got unresolved weak import binds to null");
    require(slotValue(kRelocAuthConstBase) == 0x200000002ULL,
            "__auth_got strong import binds through the resolver");
    require(slotValue(kRelocAuthConstBase + 8) == 0,
            "__auth_got unresolved weak import binds to null");

    const auto fetchOffset = [&](uint64_t preferredAddress) {
        const auto offset = mapped.offsetForVMAddress(preferredAddress, 8);
        require(offset.has_value(), "patched stub slot is materialized");
        return *offset;
    };
    // Stub0's symbol has no __auth_got slot: it must use synthetic extra slot.
    uint64_t stub0Target = 0;
    status = decodeRelocAdrpAdd(mapped.bytes(),
                                fetchOffset(kRelocTextBase + 0x800),
                                kRelocTextBase + 0x800, stub0Target);
    require(static_cast<bool>(status), status.message.c_str());
    require(stub0Target != kRelocAuthConstBase &&
                mapped.offsetForVMAddress(stub0Target, 8).has_value(),
            "auth stub without __auth_got slot uses a synthetic GOT slot");
    require(slotValue(stub0Target) == 0x200000001ULL,
            "synthetic auth-stub GOT slot holds the resolved import");
    require(slotValue(kRelocTextBase + 0x808) ==
                0xd71f0a11f9400230ULL,
            "auth stub load/branch instructions are preserved");
    // Stub1's symbol already has an __auth_got slot.
    uint64_t stub1Target = 0;
    status = decodeRelocAdrpAdd(mapped.bytes(),
                                fetchOffset(kRelocTextBase + 0x810),
                                kRelocTextBase + 0x810, stub1Target);
    require(static_cast<bool>(status), status.message.c_str());
    require(stub1Target == kRelocAuthConstBase,
            "auth stub with __auth_got slot targets the image-local slot");

    uint64_t objcStubTarget = 0;
    status = decodeRelocAdrpAdd(mapped.bytes(),
                                fetchOffset(kRelocTextBase + 0x908),
                                kRelocTextBase + 0x908, objcStubTarget);
    require(static_cast<bool>(status), status.message.c_str());
    require(objcStubTarget != kRelocObjcStubPoolSlot &&
                mapped.offsetForVMAddress(objcStubTarget, 8).has_value() &&
                slotValue(objcStubTarget) == 0x66660000ULL,
            "__objc_stubs pool reference is redirected to a synthetic slot");
    require(readLittle64(mapped.bytes(), fetchOffset(kRelocTextBase + 0x900)) ==
                0xf941182190000001ULL,
            "__objc_stubs selector-load prologue is preserved");

    bool sawAuthRecord = false;
    bool sawCrossBind = false;
    for (const auto& record : fixups.fixups) {
        if (record.preferredLocation == kRelocDataConstBase + 0x108) {
            sawAuthRecord = record.authenticationRequired &&
                            record.diversity == 0x1234 &&
                            record.addressDiversity && record.key == 2 &&
                            record.pointerFormat == 13;
        }
        if (record.preferredLocation == kRelocDataConstBase + 0x120) {
            sawCrossBind = record.kind == FixupKind::Bind &&
                           record.symbolName == "_dep_symbol";
        }
    }
    require(sawAuthRecord, "authenticated shared-cache fixup records PAC metadata");
    require(sawCrossBind, "cross-image provider bind is recorded as a bind fixup");
}

void testSharedCacheRelocationFailures() {
    using namespace mosaic::loader;
    auto fixture = makeRelocatableFixture();
    const auto expectUnchanged = [](std::span<const uint8_t> before,
                                    const MappedImage& image) {
        require(before.size() == image.bytes().size() &&
                    std::equal(before.begin(), before.end(), image.bytes().begin()),
                "failed relocation does not mutate the image");
    };
    MachOLoader loader;
    SharedCacheRelocation relocation;
    auto signer = [](uint64_t target, const FixupRecord&) -> std::optional<uint64_t> {
        return target;
    };
    SharedCacheGuestImageResolver guestResolver =
        [](std::string_view library,
           uint64_t preferredAddress) -> std::optional<uint64_t> {
        if (library == "@rpath/OtherGuest.dylib" &&
            preferredAddress == kRelocOtherGuestTarget) {
            return 0x7777000050ULL;
        }
        return std::nullopt;
    };
    auto goodResolver = [](const ImportedSymbol& imported) -> std::optional<uint64_t> {
        if (imported.name == "_import_one") return 0x200000001ULL;
        if (imported.name == "_import_two") return 0x200000002ULL;
        if (imported.name == "_dep_symbol") return 0x55550000ULL;
        if (imported.name == "_objc_msgSend") return 0x66660000ULL;
        if (imported.name == "_weak_import" ||
            imported.name == "_missing_weak") return std::nullopt;
        return std::nullopt;
    };

    // Missing sidecar fails closed before mutating the image.
    {
        TemporaryFile file(fixture.image);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(static_cast<bool>(status), status.message.c_str());
        const std::vector<uint8_t> before(mapped.bytes().begin(), mapped.bytes().end());
        ChainedFixupsInfo fixups;
        status = relocation.apply(file.path().string(), mapped, goodResolver, fixups, signer);
        require(!status && status.code == mosaic::core::StatusCode::NotFound,
                "missing slide-info sidecar fails closed as NotFound");
        require(status.message.find(".mosaic-slideinfo") != std::string::npos,
                "missing sidecar error names the sidecar convention");
        require(!fixups.applied, "missing sidecar does not claim relocation");
        expectUnchanged(before, mapped);
    }
    // Malformed/truncated sidecar fails closed.
    {
        TemporaryFile file(fixture.image);
        const std::filesystem::path sidecarPath =
            std::string(file.path().string()) + ".mosaic-slideinfo";
        SiblingCleanup cleanup(sidecarPath);
        std::vector<uint8_t> truncated(fixture.sidecar.begin(),
                                       fixture.sidecar.begin() + 40);
        writeSidecarBytes(sidecarPath, truncated);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(static_cast<bool>(status), status.message.c_str());
        const std::vector<uint8_t> before(mapped.bytes().begin(), mapped.bytes().end());
        ChainedFixupsInfo fixups;
        status = relocation.apply(file.path().string(), mapped, goodResolver, fixups, signer);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "truncated slide-info sidecar fails closed as InvalidFormat");
        require(!fixups.applied, "malformed sidecar does not claim relocation");
        expectUnchanged(before, mapped);
    }
    // Bad magic is rejected.
    {
        TemporaryFile file(fixture.image);
        const std::filesystem::path sidecarPath =
            std::string(file.path().string()) + ".mosaic-slideinfo";
        SiblingCleanup cleanup(sidecarPath);
        auto sidecar = fixture.sidecar;
        sidecar[0] = 'X';
        writeSidecarBytes(sidecarPath, sidecar);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(static_cast<bool>(status), status.message.c_str());
        ChainedFixupsInfo fixups;
        status = relocation.apply(file.path().string(), mapped, goodResolver, fixups, signer);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                "slide-info sidecar with bad magic is rejected");
    }
    // Unresolved strong import rejects relocation before any mutation.
    {
        TemporaryFile file(fixture.image);
        const std::filesystem::path sidecarPath =
            std::string(file.path().string()) + ".mosaic-slideinfo";
        SiblingCleanup cleanup(sidecarPath);
        writeSidecarBytes(sidecarPath, fixture.sidecar);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(static_cast<bool>(status), status.message.c_str());
        const std::vector<uint8_t> before(mapped.bytes().begin(), mapped.bytes().end());
        auto failingResolver =
            [](const ImportedSymbol& imported) -> std::optional<uint64_t> {
            if (imported.name == "_import_one") return std::nullopt;
            if (imported.name == "_import_two") return 0x200000002ULL;
            return std::nullopt;
        };
        ChainedFixupsInfo fixups;
        status = relocation.apply(file.path().string(), mapped, failingResolver, fixups, signer);
        require(!status && status.code == mosaic::core::StatusCode::NotFound,
                "unresolved strong import fails shared-cache relocation");
        require(status.message.find("_import_one") != std::string::npos,
                "unresolved import error names the symbol");
        require(!fixups.applied, "failed import resolution does not claim relocation");
        expectUnchanged(before, mapped);
    }
    // Authenticated pointers require a signer.
    {
        TemporaryFile file(fixture.image);
        const std::filesystem::path sidecarPath =
            std::string(file.path().string()) + ".mosaic-slideinfo";
        SiblingCleanup cleanup(sidecarPath);
        writeSidecarBytes(sidecarPath, fixture.sidecar);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(static_cast<bool>(status), status.message.c_str());
        ChainedFixupsInfo fixups;
        status = relocation.apply(file.path().string(), mapped, goodResolver, fixups);
        require(!status && status.code == mosaic::core::StatusCode::Unsupported,
                "authenticated shared-cache fixup without signer fails closed");
    }
    // A pointer to an unrecorded cache address is rejected.
    {
        auto bad = makeRelocatableFixture();
        writeRelocPointer(bad.image, 0x4128, 0x1fb999990ULL, false, 0, false,
                          false, 0, 0);
        TemporaryFile file(bad.image);
        const std::filesystem::path sidecarPath =
            std::string(file.path().string()) + ".mosaic-slideinfo";
        SiblingCleanup cleanup(sidecarPath);
        writeSidecarBytes(sidecarPath, bad.sidecar);
        MappedImage mapped;
        auto status = loader.materializeImage(file.path().string(), 0, mapped);
        require(static_cast<bool>(status), status.message.c_str());
        ChainedFixupsInfo fixups;
        status = relocation.apply(file.path().string(), mapped, goodResolver, fixups,
                                  signer, guestResolver);
        require(!status && status.code == mosaic::core::StatusCode::InvalidFormat,
                (std::string("unrecorded shared-cache pointer target fails closed: ") +
                 status.message).c_str());
        require(status.message.find("unrecorded cache address") != std::string::npos,
                "unrecorded target error explains the missing slide record");
    }
}

}  // namespace

int main() {
    testSparseMaterialization();
    testSharedCacheImports();
    testMalformedInputs();
    testSharedCacheRelocation();
    testSharedCacheRelocationFailures();
    std::cout << "shared-cache sparse loader tests passed\n";
    return 0;
}
