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

}  // namespace

int main() {
    testSparseMaterialization();
    testSharedCacheImports();
    testMalformedInputs();
    std::cout << "shared-cache sparse loader tests passed\n";
    return 0;
}
