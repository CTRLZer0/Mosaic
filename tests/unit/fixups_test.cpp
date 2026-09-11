#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

#include <mosaic/core/Status.h>
#include <mosaic/loader/ChainedFixups.h>
#include <mosaic/loader/CodeSignature.h>
#include <mosaic/loader/LegacyDyldFixups.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>

#include "TestSupport.h"

namespace {

class TemporaryFile {
public:
    explicit TemporaryFile(std::span<const uint8_t> contents) {
        path_ = std::filesystem::temp_directory_path() /
                ("mosaic-arm64e-fixups-" + std::to_string(getpid()) + ".bin");
        std::ofstream output(path_, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(contents.data()),
                     static_cast<std::streamsize>(contents.size()));
    }

    ~TemporaryFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }

    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

std::vector<uint8_t> readFile(const std::string& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    require(static_cast<bool>(input), "fixup test can read fixture image");
    const auto size = input.tellg();
    require(size >= 0, "fixup fixture size is available");
    std::vector<uint8_t> bytes(static_cast<size_t>(size));
    input.seekg(0);
    require(bytes.empty() ||
                static_cast<bool>(input.read(reinterpret_cast<char*>(bytes.data()), size)),
            "fixup test reads the complete fixture image");
    return bytes;
}

void writeLittle16(std::span<uint8_t> bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8U);
}

void writeLittle32(std::span<uint8_t> bytes, size_t offset, uint32_t value) {
    for (unsigned int byte = 0; byte < 4; ++byte) {
        bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

void writeLittle64(std::span<uint8_t> bytes, size_t offset, uint64_t value) {
    for (unsigned int byte = 0; byte < 8; ++byte) {
        bytes[offset + byte] = static_cast<uint8_t>(value >> (byte * 8U));
    }
}

void appendULEB128(std::vector<uint8_t>& bytes, uint64_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>(value & 0x7fU);
        value >>= 7U;
        if (value != 0) byte |= 0x80U;
        bytes.push_back(byte);
    } while (value != 0);
}

void writeSegment(std::span<uint8_t> bytes, size_t offset, std::string_view name,
                  uint64_t vmAddress, uint64_t fileOffset, int32_t protections) {
    writeLittle32(bytes, offset, 0x19);  // LC_SEGMENT_64
    writeLittle32(bytes, offset + 4, 72);
    std::memcpy(bytes.data() + offset + 8, name.data(), name.size());
    writeLittle64(bytes, offset + 24, vmAddress);
    writeLittle64(bytes, offset + 32, 0x1000);
    writeLittle64(bytes, offset + 40, fileOffset);
    writeLittle64(bytes, offset + 48, 0x1000);
    writeLittle32(bytes, offset + 56, static_cast<uint32_t>(protections));
    writeLittle32(bytes, offset + 60, static_cast<uint32_t>(protections));
}

std::vector<uint8_t> makeArm64eFixupImage() {
    constexpr size_t kFixupDataOffset = 0x2000;
    constexpr size_t kFixupDataSize = 88;
    std::vector<uint8_t> bytes(kFixupDataOffset + 0x1000, 0);

    writeLittle32(bytes, 0, 0xfeedfacf);   // MH_MAGIC_64
    writeLittle32(bytes, 4, 0x0100000c);   // CPU_TYPE_ARM64
    writeLittle32(bytes, 8, 2);            // CPU_SUBTYPE_ARM64E
    writeLittle32(bytes, 12, 2);           // MH_EXECUTE
    writeLittle32(bytes, 16, 5);           // ncmds
    writeLittle32(bytes, 20, 256);         // sizeofcmds
    writeSegment(bytes, 32, "__TEXT", 0x100000000ULL, 0, 5);
    writeSegment(bytes, 104, "__DATA", 0x100001000ULL, 0x1000, 3);
    writeSegment(bytes, 176, "__LINKEDIT", 0x100002000ULL, 0x2000, 1);

    writeLittle32(bytes, 248, 0x80000028);  // LC_MAIN
    writeLittle32(bytes, 252, 24);
    writeLittle64(bytes, 256, 0x200);
    writeLittle32(bytes, 272, 0x80000034);  // LC_DYLD_CHAINED_FIXUPS
    writeLittle32(bytes, 276, 16);
    writeLittle32(bytes, 280, kFixupDataOffset);
    writeLittle32(bytes, 284, kFixupDataSize);

    const uint64_t bind = (uint64_t{3} << 32U) | (uint64_t{1} << 51U) |
                          (uint64_t{1} << 62U);
    writeLittle64(bytes, 0x1000, bind);
    const uint64_t authenticatedRebase = 0x200 | (uint64_t{0x1234} << 32U) |
                                         (uint64_t{1} << 48U) |
                                         (uint64_t{2} << 49U) |
                                         (uint64_t{1} << 63U);
    writeLittle64(bytes, 0x1008, authenticatedRebase);

    auto fixups = std::span(bytes).subspan(kFixupDataOffset, kFixupDataSize);
    writeLittle32(fixups, 0, 0);    // fixups_version
    writeLittle32(fixups, 4, 28);   // starts_offset
    writeLittle32(fixups, 8, 68);   // imports_offset
    writeLittle32(fixups, 12, 72);  // symbols_offset
    writeLittle32(fixups, 16, 1);   // imports_count
    writeLittle32(fixups, 20, 1);   // DYLD_CHAINED_IMPORT
    writeLittle32(fixups, 24, 0);   // uncompressed symbols
    writeLittle32(fixups, 28, 3);   // seg_count
    writeLittle32(fixups, 32, 0);
    writeLittle32(fixups, 36, 16);
    writeLittle32(fixups, 40, 0);
    writeLittle32(fixups, 44, 24);      // starts-in-segment size
    writeLittle16(fixups, 48, 0x1000);  // page_size
    writeLittle16(fixups, 50, 9);       // DYLD_CHAINED_PTR_ARM64E_USERLAND
    writeLittle64(fixups, 52, 0x1000);  // segment_offset
    writeLittle32(fixups, 60, 0);
    writeLittle16(fixups, 64, 1);       // page_count
    writeLittle16(fixups, 66, 0);       // page_start
    writeLittle32(fixups, 68, 1);       // lib ordinal 1, name offset 0
    constexpr std::string_view kSymbol = "_arm64e_target";
    std::memcpy(fixups.data() + 72, kSymbol.data(), kSymbol.size());
    return bytes;
}

uint64_t readLittle64(std::span<const uint8_t> bytes, size_t offset) {
    uint64_t value = 0;
    for (unsigned int byte = 0; byte < 8; ++byte) {
        value |= static_cast<uint64_t>(bytes[offset + byte]) << (byte * 8U);
    }
    return value;
}

void testApplication(const std::string& path, bool expectsRebases) {
    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInfo imageInfo;
    auto status = loader.inspectImage(path, imageInfo);
    require(static_cast<bool>(status), status.message);
    require(imageInfo.chainedFixups.has_value(), "test app exposes LC_DYLD_CHAINED_FIXUPS");

    mosaic::loader::CodeSignatureVerifier signatureVerifier;
    mosaic::loader::CodeSignatureInfo signature;
    status = signatureVerifier.verify(path, imageInfo, signature);
    require(static_cast<bool>(status), status.message);
    require(signature.codeSlotsValid, "fixups are applied only after code integrity succeeds");

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(path, 0, mapped);
    require(static_cast<bool>(status), status.message);

    mosaic::loader::ChainedFixups fixups;
    mosaic::loader::ChainedFixupsInfo fixupInfo;
    const mosaic::loader::SymbolResolver resolver = [](const auto& imported) {
        const uint64_t bucket = std::hash<std::string>{}(imported.name) & 0xfffffU;
        return std::optional<uint64_t>(0x700000000ULL + bucket * 16);
    };
    status = fixups.apply(path, mapped, resolver, fixupInfo);
    require(static_cast<bool>(status), status.message);
    require(fixupInfo.present && fixupInfo.applied, "chained-fixup payload is applied");
    require(!fixupInfo.imports.empty(), "chained-fixup import table is decoded");
    require(fixupInfo.bindCount() > 0, "test app applies symbol binds");
    if (expectsRebases) {
        require(fixupInfo.rebaseCount() > 0, "Objective-C test app applies internal rebases");
    }
    for (const auto& fixup : fixupInfo.fixups) {
        const auto offset = mapped.offsetForVMAddress(fixup.preferredLocation, 8);
        require(offset.has_value(), "fixup record points into mapped guest memory");
        require(readLittle64(mapped.bytes(), *offset) == fixup.relocatedValue,
                "relocated pointer contains its resolved target");
    }
}

void testArm64eAuthentication() {
    const auto fixtureBytes = makeArm64eFixupImage();
    TemporaryFile fixture(fixtureBytes);
    mosaic::loader::MachOLoader loader;
    mosaic::loader::MappedImage mapped;
    auto status = loader.materializeImage(fixture.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message);
    require(mapped.info().architecture == mosaic::loader::Architecture::Arm64e,
            "synthetic fixup image is ARM64e");

    const mosaic::loader::SymbolResolver resolver = [](const auto& imported) {
        require(imported.name == "_arm64e_target", "ARM64e import name is decoded");
        return std::optional<uint64_t>(0x700000000ULL);
    };
    mosaic::loader::ChainedFixups fixups;
    mosaic::loader::ChainedFixupsInfo missingSigner;
    const std::vector<uint8_t> unrelocatedBytes(mapped.bytes().begin(), mapped.bytes().end());
    status = fixups.apply(fixture.path().string(), mapped, resolver, missingSigner);
    require(status.code == mosaic::core::StatusCode::Unsupported,
            "authenticated ARM64e pointer cannot be emitted without a signer");
    require(std::equal(mapped.bytes().begin(), mapped.bytes().end(), unrelocatedBytes.begin()),
            "failed relocation leaves guest memory unchanged");

    status = loader.materializeImage(fixture.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message);
    mosaic::loader::ChainedFixupsInfo applied;
    const mosaic::loader::AuthenticatedPointerSigner signer =
        [](uint64_t target, const auto& fixup) {
        require(fixup.diversity == 0x1234 && fixup.addressDiversity && fixup.key == 2,
                "ARM64e authentication metadata is preserved");
        return std::optional<uint64_t>(target | 0xa000000000000000ULL);
    };
    status = fixups.apply(fixture.path().string(), mapped, resolver, applied, signer);
    require(static_cast<bool>(status), status.message);
    require(applied.bindCount() == 1 && applied.rebaseCount() == 1,
            "ARM64e bind and authenticated rebase are both applied");
    require(applied.authenticatedCount() == 1,
            "ARM64e authenticated pointer is reported separately");
    require(applied.fixups[0].targetAddress == 0x700000003ULL,
            "ARM64e signed bind addend is sign-extended and applied");
    require(applied.fixups[1].targetAddress == 0x100000200ULL,
            "ARM64e authenticated rebase uses the image-relative target");
    require(applied.fixups[1].relocatedValue == 0xa000000100000200ULL,
            "ARM64e signer controls the emitted authenticated value");
}

void testLegacyApplication(const std::string& path) {
    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInfo imageInfo;
    auto status = loader.inspectImage(path, imageInfo);
    require(static_cast<bool>(status), status.message);
    require(imageInfo.dyldInfo.has_value(),
            "legacy test app exposes LC_DYLD_INFO_ONLY");
    require(!imageInfo.chainedFixups.has_value(),
            "legacy test app was linked without chained fixups");

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(path, 0, mapped);
    require(static_cast<bool>(status), status.message);
    const uint64_t preferredBase = mapped.preferredBaseAddress();
    status = loader.materializeImage(path, preferredBase + 0x4000, mapped);
    require(static_cast<bool>(status), status.message);

    mosaic::loader::ChainedFixupsInfo fixupInfo;
    bool sawPuts = false;
    bool sawLazyPuts = false;
    status = mosaic::loader::LegacyDyldFixups().apply(
        path, mapped,
        [&sawPuts, &sawLazyPuts](const auto& imported) {
            sawPuts = sawPuts || imported.name == "_puts";
            sawLazyPuts = sawLazyPuts || (imported.name == "_puts" && imported.lazyBind);
            require(imported.name == "_puts" ||
                        imported.name == "_mosaic_legacy_answer" ||
                        imported.name == "dyld_stub_binder",
                    "legacy import name is decoded");
            return std::optional<uint64_t>(0x700000000ULL);
        },
        fixupInfo);
    require(static_cast<bool>(status), status.message);
    require(fixupInfo.present && fixupInfo.applied,
            "legacy dyld opcode streams are applied");
    require(fixupInfo.encoding == mosaic::loader::FixupEncoding::LegacyDyldInfo,
            "legacy fixup encoding is reported");
    require(fixupInfo.rebaseCount() > 0,
            "legacy test app applies its global pointer rebase");
    require(fixupInfo.bindCount() > 0,
            "legacy test app applies its puts bind");
    require(sawPuts, "legacy lazy-bind stream resolves puts eagerly");
    require(sawLazyPuts, "legacy resolver is told when an import comes from lazy-bind");
    for (size_t index = 0; index < fixupInfo.fixups.size(); ++index) {
        const auto& fixup = fixupInfo.fixups[index];
        const bool overwrittenLater = std::any_of(
            fixupInfo.fixups.begin() + static_cast<std::ptrdiff_t>(index + 1),
            fixupInfo.fixups.end(), [&fixup](const auto& later) {
                return later.preferredLocation == fixup.preferredLocation;
            });
        if (overwrittenLater) {
            continue;
        }
        const auto offset = mapped.offsetForVMAddress(fixup.preferredLocation, 8);
        require(offset.has_value(), "legacy fixup points into mapped guest memory");
        require(readLittle64(mapped.bytes(), *offset) == fixup.relocatedValue,
                "legacy relocated pointer contains its final target");
    }
}

void testLegacyDylib(const std::string& path) {
    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInfo imageInfo;
    auto status = loader.inspectImage(path, imageInfo);
    require(static_cast<bool>(status), status.message);
    require(imageInfo.type == mosaic::loader::ImageType::DynamicLibrary,
            "legacy guest is recognized as a dylib");
    require(imageInfo.dyldInfo.has_value() && !imageInfo.chainedFixups.has_value(),
            "legacy guest dylib exposes opcode fixups only");
    const auto exported = std::find_if(
        imageInfo.exports.begin(), imageInfo.exports.end(), [](const auto& symbol) {
            return symbol.name == "_mosaic_legacy_answer";
        });
    require(exported != imageInfo.exports.end(),
            "LC_DYLD_INFO export trie exposes the guest function");

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(path, 0, mapped);
    require(static_cast<bool>(status), status.message);
    status = loader.materializeImage(path, mapped.preferredBaseAddress() + 0x8000, mapped);
    require(static_cast<bool>(status), status.message);
    mosaic::loader::ChainedFixupsInfo fixupInfo;
    status = mosaic::loader::LegacyDyldFixups().apply(
        path, mapped,
        [](const auto&) { return std::optional<uint64_t>(0x710000000ULL); },
        fixupInfo);
    require(static_cast<bool>(status), status.message);
    require(fixupInfo.rebaseCount() > 0 && fixupInfo.bindCount() > 0,
            "legacy guest dylib applies both rebase and bind opcodes");
}

void testLegacyBindRangeBoundaryTermination(const std::string& path) {
    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInfo originalInfo;
    auto status = loader.inspectImage(path, originalInfo);
    require(static_cast<bool>(status) && originalInfo.dyldInfo.has_value(),
            "bind-boundary fixture exposes legacy dyld info");
    const auto& bind = originalInfo.dyldInfo->bind;
    require(bind.size >= 2, "bind-boundary fixture has a bind opcode stream");
    auto bytes = readFile(path);
    const size_t last = static_cast<size_t>(originalInfo.sliceOffset +
                                            bind.fileOffset + bind.size - 1);
    require(last < bytes.size() && bytes[last] == 0x00,
            "legacy fixture ends its bind stream with DONE");
    bytes[last] = 0x51;  // complete SET_TYPE_IMM(pointer) at the range boundary
    TemporaryFile fixture(bytes);

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(fixture.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message);
    mosaic::loader::ChainedFixupsInfo fixupInfo;
    status = mosaic::loader::LegacyDyldFixups().apply(
        fixture.path().string(), mapped,
        [](const auto&) { return std::optional<uint64_t>(0x732000000ULL); },
        fixupInfo);
    require(static_cast<bool>(status), status.message);
    require(fixupInfo.bindCount() > 0,
            "bind stream ending exactly at its range boundary remains valid");
}

void testLegacyRebaseRangeBoundaryTermination(const std::string& path) {
    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInfo originalInfo;
    auto status = loader.inspectImage(path, originalInfo);
    require(static_cast<bool>(status) && originalInfo.dyldInfo.has_value(),
            "boundary fixture exposes legacy dyld info");
    const auto& rebase = originalInfo.dyldInfo->rebase;
    require(rebase.size >= 2, "boundary fixture has a rebase opcode stream");
    auto bytes = readFile(path);
    const size_t last = static_cast<size_t>(originalInfo.sliceOffset +
                                            rebase.fileOffset + rebase.size - 1);
    require(last < bytes.size() && bytes[last] == 0x00,
            "legacy fixture ends its rebase stream with DONE");
    // A complete no-operand opcode at the declared range boundary is legal
    // even without an explicit DONE. This matches modern dyld's p < end loop.
    bytes[last] = 0x11;  // REBASE_OPCODE_SET_TYPE_IMM(pointer)
    TemporaryFile fixture(bytes);

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(fixture.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message);
    mosaic::loader::ChainedFixupsInfo fixupInfo;
    status = mosaic::loader::LegacyDyldFixups().apply(
        fixture.path().string(), mapped,
        [](const auto&) { return std::optional<uint64_t>(0x730000000ULL); },
        fixupInfo);
    require(static_cast<bool>(status), status.message);
    require(fixupInfo.rebaseCount() > 0,
            "rebase stream ending exactly at its range boundary remains valid");
}

void testLegacyWrappedAddressDelta(const std::string& path) {
    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInfo originalInfo;
    auto status = loader.inspectImage(path, originalInfo);
    require(static_cast<bool>(status) && originalInfo.dyldInfo.has_value(),
            "wrapped-delta fixture exposes legacy dyld info");
    const auto segment = std::find_if(
        originalInfo.segments.begin(), originalInfo.segments.end(), [](const auto& candidate) {
            return candidate.name == "__DATA" && candidate.fileSize >= 0x200 &&
                   candidate.virtualSize >= 0x200;
        });
    require(segment != originalInfo.segments.end(),
            "wrapped-delta fixture has a sufficiently large data segment");
    const size_t segmentIndex = static_cast<size_t>(segment - originalInfo.segments.begin());
    require(segmentIndex < 16, "wrapped-delta segment fits opcode immediate");

    auto bytes = readFile(path);
    const auto& dyldInfo = *originalInfo.dyldInfo;
    require(dyldInfo.bind.size >= 24, "wrapped-delta fixture has a replaceable bind stream");
    if (dyldInfo.rebase.size != 0) {
        bytes[static_cast<size_t>(originalInfo.sliceOffset + dyldInfo.rebase.fileOffset)] = 0;
    }
    if (dyldInfo.lazyBind.size != 0) {
        const size_t lazyOffset = static_cast<size_t>(
            originalInfo.sliceOffset + dyldInfo.lazyBind.fileOffset);
        std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(lazyOffset),
                    static_cast<size_t>(dyldInfo.lazyBind.size), uint8_t{0});
    }
    if (dyldInfo.weakBind.size != 0) {
        const size_t weakOffset = static_cast<size_t>(
            originalInfo.sliceOffset + dyldInfo.weakBind.fileOffset);
        std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(weakOffset),
                    static_cast<size_t>(dyldInfo.weakBind.size), uint8_t{0});
    }

    std::vector<uint8_t> opcodes;
    opcodes.push_back(0x12);  // libSystem ordinal
    opcodes.insert(opcodes.end(), {0x40, '_', 'p', 'u', 't', 's', 0x00});
    opcodes.push_back(static_cast<uint8_t>(0x70U | segmentIndex));
    appendULEB128(opcodes, 0x70);
    opcodes.push_back(0x90);  // bind at +0x70, then implicit +8
    opcodes.push_back(0x80);  // ADD_ADDR_ULEB
    constexpr uint64_t kBackwardDelta = uint64_t{0} - uint64_t{0x38};
    appendULEB128(opcodes, kBackwardDelta);  // +0x78 -> +0x40 by modulo wrap
    opcodes.push_back(0x90);  // bind at +0x40
    opcodes.push_back(0x00);
    require(opcodes.size() <= dyldInfo.bind.size,
            "wrapped-delta opcode sequence fits the fixture bind stream");
    const size_t bindOffset = static_cast<size_t>(
        originalInfo.sliceOffset + dyldInfo.bind.fileOffset);
    std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(bindOffset),
                static_cast<size_t>(dyldInfo.bind.size), uint8_t{0});
    std::copy(opcodes.begin(), opcodes.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(bindOffset));
    TemporaryFile fixture(bytes);

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(fixture.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message);
    mosaic::loader::ChainedFixupsInfo fixupInfo;
    constexpr uint64_t kPutsAddress = 0x731000000ULL;
    status = mosaic::loader::LegacyDyldFixups().apply(
        fixture.path().string(), mapped,
        [kPutsAddress](const auto& imported) {
            require(imported.name == "_puts", "wrapped-delta target symbol is decoded");
            return std::optional<uint64_t>(kPutsAddress);
        }, fixupInfo);
    require(static_cast<bool>(status), status.message);
    require(fixupInfo.bindCount() == 2,
            "wrapped legacy address delta applies both binds");
    require(fixupInfo.fixups[0].preferredLocation == segment->virtualAddress + 0x70 &&
            fixupInfo.fixups[1].preferredLocation == segment->virtualAddress + 0x40,
            "underflowed ULEB delta intentionally moves the legacy bind cursor backwards");
}

void testThreadedLegacyChain(const std::string& path) {
    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInfo originalInfo;
    auto status = loader.inspectImage(path, originalInfo);
    require(static_cast<bool>(status) && originalInfo.dyldInfo.has_value(),
            "threaded fixture exposes legacy dyld info");
    const auto segment = std::find_if(
        originalInfo.segments.begin(), originalInfo.segments.end(), [](const auto& candidate) {
            return candidate.name == "__DATA" && candidate.fileSize >= 16 &&
                   candidate.virtualSize >= 16;
        });
    require(segment != originalInfo.segments.end(),
            "threaded fixture has a writable data segment");
    const size_t segmentIndex = static_cast<size_t>(segment - originalInfo.segments.begin());
    require(segmentIndex < 16, "threaded fixture segment fits opcode immediate");

    auto bytes = readFile(path);
    const auto& dyldInfo = *originalInfo.dyldInfo;
    require(dyldInfo.rebase.size > 0 && dyldInfo.bind.size >= 18,
            "threaded fixture has replaceable opcode streams");
    bytes[static_cast<size_t>(originalInfo.sliceOffset + dyldInfo.rebase.fileOffset)] = 0;
    const size_t bindOffset =
        static_cast<size_t>(originalInfo.sliceOffset + dyldInfo.bind.fileOffset);
    std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(bindOffset),
                static_cast<size_t>(dyldInfo.bind.size), uint8_t{0});
    if (dyldInfo.lazyBind.size != 0) {
        const size_t lazyBindOffset = static_cast<size_t>(
            originalInfo.sliceOffset + dyldInfo.lazyBind.fileOffset);
        std::fill_n(bytes.begin() + static_cast<std::ptrdiff_t>(lazyBindOffset),
                    static_cast<size_t>(dyldInfo.lazyBind.size), uint8_t{0});
    }
    const std::vector<uint8_t> opcodes{
        0xd0, 0x00,                                      // target table, ld64 count quirk
        0x12,                                            // libSystem ordinal
        0x40, '_',  'p',  'u', 't', 's', 0x00,          // target symbol
        0x51, 0x90,                                      // pointer target entry
        static_cast<uint8_t>(0x70U | segmentIndex), 0x00,  // chain start
        0xd1, 0x00,                                      // apply, done
    };
    std::copy(opcodes.begin(), opcodes.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(bindOffset));

    const size_t dataOffset =
        static_cast<size_t>(originalInfo.sliceOffset + segment->fileOffset);
    const uint64_t encodedBind = (uint64_t{1} << 62U) | (uint64_t{1} << 51U);
    writeLittle64(bytes, dataOffset, encodedBind);
    const uint64_t rebaseTarget = originalInfo.segments.front().virtualAddress;
    const uint64_t encodedRebase =
        (((rebaseTarget >> 56U) & 0xffU) << 43U) |
        (rebaseTarget & 0x000007ffffffffffULL);
    writeLittle64(bytes, dataOffset + 8, encodedRebase);
    TemporaryFile fixture(bytes);

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(fixture.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message);
    constexpr uint64_t kSlide = 0xc000;
    status = loader.materializeImage(fixture.path().string(),
                                     mapped.preferredBaseAddress() + kSlide, mapped);
    require(static_cast<bool>(status), status.message);
    mosaic::loader::ChainedFixupsInfo fixupInfo;
    constexpr uint64_t kPutsAddress = 0x730000000ULL;
    status = mosaic::loader::LegacyDyldFixups().apply(
        fixture.path().string(), mapped,
        [kPutsAddress](const auto& imported) {
            require(imported.name == "_puts", "threaded target symbol is decoded");
            return std::optional<uint64_t>(kPutsAddress);
        },
        fixupInfo);
    require(static_cast<bool>(status), status.message);
    require(fixupInfo.bindCount() == 1 && fixupInfo.rebaseCount() == 1,
            "threaded chain applies one bind followed by one rebase");
    const uint64_t preferredLocation = segment->virtualAddress;
    const auto first = mapped.offsetForVMAddress(preferredLocation, 16);
    require(first.has_value(), "threaded chain remains inside guest memory");
    require(readLittle64(mapped.bytes(), *first) == kPutsAddress,
            "threaded bind writes its resolved target");
    require(readLittle64(mapped.bytes(), *first + 8) == rebaseTarget + kSlide,
            "threaded rebase reconstructs and slides its packed target");
}

void testLegacyFailureIsTransactional(const std::string& path) {
    mosaic::loader::MachOLoader loader;
    mosaic::loader::ImageInfo originalInfo;
    auto status = loader.inspectImage(path, originalInfo);
    require(static_cast<bool>(status) && originalInfo.dyldInfo.has_value(),
            "transaction fixture exposes legacy dyld info");
    auto bytes = readFile(path);
    const uint64_t bindOffset = originalInfo.sliceOffset +
                                originalInfo.dyldInfo->bind.fileOffset;
    require(bindOffset < bytes.size() && originalInfo.dyldInfo->bind.size > 0,
            "transaction fixture has a mutable bind opcode");
    bytes[static_cast<size_t>(bindOffset)] = 0xd2;  // unknown threaded sub-opcode
    TemporaryFile malformed(bytes);

    mosaic::loader::MappedImage mapped;
    status = loader.materializeImage(malformed.path().string(), 0, mapped);
    require(static_cast<bool>(status), status.message);
    status = loader.materializeImage(
        malformed.path().string(), mapped.preferredBaseAddress() + 0x4000, mapped);
    require(static_cast<bool>(status), status.message);
    const std::vector<uint8_t> before(mapped.bytes().begin(), mapped.bytes().end());
    mosaic::loader::ChainedFixupsInfo fixupInfo;
    status = mosaic::loader::LegacyDyldFixups().apply(
        malformed.path().string(), mapped,
        [](const auto&) { return std::optional<uint64_t>(0x720000000ULL); },
        fixupInfo);
    require(status.code == mosaic::core::StatusCode::InvalidFormat,
            "unknown threaded legacy bind sub-opcode is rejected");
    require(std::equal(mapped.bytes().begin(), mapped.bytes().end(), before.begin()),
            "failed legacy relocation leaves guest memory unchanged");
}

}  // namespace

int main(int argc, char** argv) try {
    require(argc == 5,
            "fixup test receives chained and legacy bundle executables");
    testApplication(argv[1], false);
    testApplication(argv[2], true);
    testArm64eAuthentication();
    testLegacyApplication(argv[3]);
    testLegacyDylib(argv[4]);
    testLegacyBindRangeBoundaryTermination(argv[3]);
    testLegacyRebaseRangeBoundaryTermination(argv[3]);
    testLegacyWrappedAddressDelta(argv[3]);
    testThreadedLegacyChain(argv[3]);
    testLegacyFailureIsTransactional(argv[3]);

    mosaic::loader::MachOLoader loader;
    mosaic::loader::MappedImage unresolvedImage;
    auto status = loader.materializeImage(argv[1], 0, unresolvedImage);
    require(static_cast<bool>(status), status.message);
    mosaic::loader::ChainedFixupsInfo unresolvedInfo;
    status = mosaic::loader::ChainedFixups().apply(
        argv[1], unresolvedImage,
        [](const auto&) -> std::optional<uint64_t> { return std::nullopt; }, unresolvedInfo);
    require(status.code == mosaic::core::StatusCode::NotFound,
            "an unresolved required import blocks relocation");

    std::cout << "Mach-O fixup tests passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "Mach-O fixup test failed: " << error.what() << '\n';
    return 1;
}
