/*
 * Mosaic — end-to-end AOT32 compiler contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <AOT32Compiler.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>

using namespace mosaic::legacy32;

namespace {

void putLE32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset + 0U] = static_cast<uint8_t>(value);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3U] = static_cast<uint8_t>(value >> 24U);
}

std::vector<uint8_t> makeExecutable() {
    constexpr size_t kFileSize = 0x1000U;
    constexpr uint32_t kSegmentCommandSize = 56U;
    constexpr uint32_t kThreadCommandSize = 16U + 17U * sizeof(uint32_t);
    constexpr uint32_t kLinkeditDataCommandSize = 16U;
    constexpr uint32_t kCodeOffset = 0x200U;
    constexpr uint32_t kFunctionStartsOffset = 0x300U;
    constexpr uint32_t kExportsOffset = 0x320U;
    constexpr uint32_t kExportsSize = 15U;

    std::vector<uint8_t> bytes(kFileSize, 0);
    putLE32(bytes, 0U, 0xfeedfaceU); // MH_MAGIC
    putLE32(bytes, 4U, 12U);         // CPU_TYPE_ARM
    putLE32(bytes, 8U, 9U);          // CPU_SUBTYPE_ARM_V7
    putLE32(bytes, 12U, 2U);         // MH_EXECUTE
    putLE32(bytes, 16U, 4U);
    putLE32(bytes, 20U, kSegmentCommandSize + kThreadCommandSize +
                           2U * kLinkeditDataCommandSize);
    putLE32(bytes, 24U, 0U);

    const size_t segment = 28U;
    putLE32(bytes, segment + 0U, 1U); // LC_SEGMENT
    putLE32(bytes, segment + 4U, kSegmentCommandSize);
    const std::string text = "__TEXT";
    for (size_t index = 0; index < text.size(); ++index) {
        bytes[segment + 8U + index] = static_cast<uint8_t>(text[index]);
    }
    putLE32(bytes, segment + 24U, 0x1000U); // vmaddr
    putLE32(bytes, segment + 28U, 0x1000U); // vmsize
    putLE32(bytes, segment + 32U, 0U);      // fileoff
    putLE32(bytes, segment + 36U, 0x1000U); // filesize
    putLE32(bytes, segment + 40U, 7U);      // maxprot
    putLE32(bytes, segment + 44U, 5U);      // initprot R|X
    putLE32(bytes, segment + 48U, 0U);      // nsects
    putLE32(bytes, segment + 52U, 0U);

    const size_t thread = segment + kSegmentCommandSize;
    putLE32(bytes, thread + 0U, 5U); // LC_UNIXTHREAD
    putLE32(bytes, thread + 4U, kThreadCommandSize);
    putLE32(bytes, thread + 8U, 1U); // ARM_THREAD_STATE
    putLE32(bytes, thread + 12U, 17U);
    putLE32(bytes, thread + 16U + 13U * 4U, 0x2efffff0U); // SP
    putLE32(bytes, thread + 16U + 15U * 4U, 0x1201U);     // Thumb-marked PC
    putLE32(bytes, thread + 16U + 16U * 4U, 0U);          // CPSR; decoder derives T

    const size_t starts = thread + kThreadCommandSize;
    putLE32(bytes, starts + 0U, 0x26U); // LC_FUNCTION_STARTS
    putLE32(bytes, starts + 4U, kLinkeditDataCommandSize);
    putLE32(bytes, starts + 8U, kFunctionStartsOffset);
    putLE32(bytes, starts + 12U, 3U);

    const size_t exports = starts + kLinkeditDataCommandSize;
    putLE32(bytes, exports + 0U, 0x80000033U); // LC_DYLD_EXPORTS_TRIE
    putLE32(bytes, exports + 4U, kLinkeditDataCommandSize);
    putLE32(bytes, exports + 8U, kExportsOffset);
    putLE32(bytes, exports + 12U, kExportsSize);

    // __TEXT + 0x201 = encoded function pointer 0x1201. The low bit records
    // Thumb while the AOT block key is canonicalized to (0x1200, Thumb).
    bytes[kFunctionStartsOffset + 0U] = 0x81U;
    bytes[kFunctionStartsOffset + 1U] = 0x04U;
    bytes[kFunctionStartsOffset + 2U] = 0x00U;

    // Minimal export trie:
    //   root --"_entry"--> regular export at image offset 0x201.
    // This deliberately names the same code as LC_FUNCTION_STARTS so the
    // compiler report sees both sources while graph identity deduplicates them.
    constexpr uint8_t exportTrie[kExportsSize] = {
        0x00U, 0x01U,
        '_', 'e', 'n', 't', 'r', 'y', 0x00U, 0x0AU,
        0x03U, 0x00U, 0x81U, 0x04U, 0x00U,
    };
    for (size_t index = 0; index < kExportsSize; ++index) {
        bytes[kExportsOffset + index] = exportTrie[index];
    }

    // Thumb: B .
    bytes[kCodeOffset + 0U] = 0xFEU;
    bytes[kCodeOffset + 1U] = 0xE7U;
    return bytes;
}

std::vector<uint8_t> makeLCMainExecutable() {
    constexpr uint32_t kSegmentCommandSize = 56U;
    constexpr uint32_t kThreadCommandSize = 16U + 17U * sizeof(uint32_t);
    constexpr uint32_t kMainCommandSize = 24U;
    constexpr uint32_t kLinkeditDataCommandSize = 16U;
    auto bytes = makeExecutable();

    const size_t commandBase = 28U + kSegmentCommandSize;
    const size_t oldStarts = commandBase + kThreadCommandSize;
    const size_t oldExports = oldStarts + kLinkeditDataCommandSize;
    std::array<uint8_t, kLinkeditDataCommandSize> starts{};
    std::array<uint8_t, kLinkeditDataCommandSize> exports{};
    std::copy_n(bytes.begin() + oldStarts, starts.size(), starts.begin());
    std::copy_n(bytes.begin() + oldExports, exports.size(), exports.begin());

    putLE32(bytes, 20U, kSegmentCommandSize + kMainCommandSize +
                           2U * kLinkeditDataCommandSize);
    std::fill(bytes.begin() + commandBase, bytes.begin() + oldExports + exports.size(), 0U);
    putLE32(bytes, commandBase + 0U, 0x80000028U); // LC_MAIN
    putLE32(bytes, commandBase + 4U, kMainCommandSize);
    putLE32(bytes, commandBase + 8U, 0x201U); // canonical file offset 0x200 + Thumb bit
    putLE32(bytes, commandBase + 12U, 0U);
    putLE32(bytes, commandBase + 16U, 0U);
    putLE32(bytes, commandBase + 20U, 0U);
    std::copy(starts.begin(), starts.end(), bytes.begin() + commandBase + kMainCommandSize);
    std::copy(exports.begin(), exports.end(),
              bytes.begin() + commandBase + kMainCommandSize + kLinkeditDataCommandSize);
    return bytes;
}

void writeFile(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    assert(stream.good());
}

}  // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-aot32-compiler-" +
         std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);
    const auto executablePath = root / "LegacyApp";
    const auto artifactPath = root / "LegacyApp.mo32";
    writeFile(executablePath, makeExecutable());

    AOT32CompileConfig config;
    config.graph.maximumBlocks = 8U;
    config.graph.maximumInstructionsPerBlock = 8U;
    config.graph.maximumBytesPerBlock = 32U;

    AOT32Artifact artifact;
    AOT32CompileReport report;
    assert(AOT32Compiler::compileExecutable(executablePath.string(), config,
                                            artifact, &report));
    assert(report.guestEntryPoint == 0x1200U);
    assert(report.entryMode == AOT32BlockMode::Thumb);
    assert(report.callerSeedCount == 0U);
    assert(report.functionStartSeedCount == 1U);
    assert(report.exportSeedCount == 1U);
    assert(report.moduleInitializerSeedCount == 0U);
    assert(report.totalStaticSeedCount == 2U);
    assert(report.compiledBlockCount == 1U);
    assert((artifact.header.flags & kAOT32FlagEntryThumb) != 0U);
    assert(artifact.header.guestEntryPoint == 0x1200U);
    assert(artifact.header.guestPreferredBase == 0x1000U);
    assert(AOT32Image::findBlock(artifact, 0x1200U,
                                 AOT32BlockMode::Thumb) != nullptr);

    report = {};
    assert(AOT32Compiler::compileExecutableToFile(executablePath.string(),
                                                  artifactPath.string(),
                                                  config, &report));
    assert(report.exportSeedCount == 1U);
    assert(report.compiledBlockCount == 1U);
    assert(std::filesystem::exists(artifactPath));

    AOT32Artifact persisted;
    assert(AOT32Image::read(artifactPath.string(), persisted));
    assert(AOT32Image::validate(persisted));
    assert(persisted.header.guestEntryPoint == artifact.header.guestEntryPoint);
    assert(persisted.blocks.size() == artifact.blocks.size());
    assert(persisted.code == artifact.code);

    const auto lcMainPath = root / "LegacyMain";
    writeFile(lcMainPath, makeLCMainExecutable());
    AOT32Artifact lcMainArtifact;
    AOT32CompileReport lcMainReport;
    assert(AOT32Compiler::compileExecutable(lcMainPath.string(), config,
                                            lcMainArtifact, &lcMainReport));
    assert(lcMainReport.guestEntryPoint == 0x1200U);
    assert(lcMainReport.entryMode == AOT32BlockMode::Thumb);
    assert((lcMainArtifact.header.flags & kAOT32FlagEntryThumb) != 0U);
    assert(AOT32Image::findBlock(lcMainArtifact, 0x1200U, AOT32BlockMode::Thumb) != nullptr);

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
