/*
 * Mosaic — host-side ARM32 application runner contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Legacy32ApplicationRunner.h>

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
    constexpr uint32_t kSegmentCommandSize = 56U;
    constexpr uint32_t kThreadCommandSize = 16U + 17U * sizeof(uint32_t);
    std::vector<uint8_t> bytes(0x1000U, 0U);

    putLE32(bytes, 0U, 0xfeedfaceU);
    putLE32(bytes, 4U, 12U);
    putLE32(bytes, 8U, 9U);
    putLE32(bytes, 12U, 2U);
    putLE32(bytes, 16U, 2U);
    putLE32(bytes, 20U, kSegmentCommandSize + kThreadCommandSize);

    const size_t segment = 28U;
    putLE32(bytes, segment + 0U, 1U);
    putLE32(bytes, segment + 4U, kSegmentCommandSize);
    const std::string text = "__TEXT";
    for (size_t index = 0; index < text.size(); ++index)
        bytes[segment + 8U + index] = static_cast<uint8_t>(text[index]);
    putLE32(bytes, segment + 24U, 0x1000U);
    putLE32(bytes, segment + 28U, 0x1000U);
    putLE32(bytes, segment + 36U, 0x1000U);
    putLE32(bytes, segment + 40U, 7U);
    putLE32(bytes, segment + 44U, 5U);
    const size_t thread = segment + kSegmentCommandSize;
    putLE32(bytes, thread + 0U, 5U);
    putLE32(bytes, thread + 4U, kThreadCommandSize);
    putLE32(bytes, thread + 8U, 1U);
    putLE32(bytes, thread + 12U, 17U);
    putLE32(bytes, thread + 16U + 13U * 4U, 0x2efffff0U);
    putLE32(bytes, thread + 16U + 15U * 4U, 0x1200U);

    // mov r0,#42 ; mov r12,#1 ; svc #0x80
    putLE32(bytes, 0x200U, 0xE3A0002AU);
    putLE32(bytes, 0x204U, 0xE3A0C001U);
    putLE32(bytes, 0x208U, 0xEF000080U);
    return bytes;
}

std::vector<uint8_t> makeMainArgumentExecutable() {
    constexpr uint32_t kSegmentCommandSize = 56U;
    constexpr uint32_t kThreadCommandSize = 16U + 17U * sizeof(uint32_t);
    constexpr uint32_t kMainCommandSize = 24U;
    auto bytes = makeExecutable();

    putLE32(bytes, 16U, 3U);
    putLE32(bytes, 20U, kSegmentCommandSize + kThreadCommandSize + kMainCommandSize);
    const size_t main = 28U + kSegmentCommandSize + kThreadCommandSize;
    putLE32(bytes, main + 0U, 0x80000028U);
    putLE32(bytes, main + 4U, kMainCommandSize);
    putLE32(bytes, main + 8U, 0x200U);
    putLE32(bytes, main + 12U, 0U);
    putLE32(bytes, main + 16U, 0U);
    putLE32(bytes, main + 20U, 0U);

    // Return argc + argv[1][0].  With one guest argument "Zebra" the result
    // must be 2 + 'Z' = 92, proving both LC_MAIN AAPCS registers and argv data.
    putLE32(bytes, 0x200U, 0xE5912004U); // ldr  r2, [r1, #4]
    putLE32(bytes, 0x204U, 0xE5D22000U); // ldrb r2, [r2]
    putLE32(bytes, 0x208U, 0xE0800002U); // add  r0, r0, r2
    putLE32(bytes, 0x20cU, 0xE12FFF1EU); // bx   lr
    return bytes;
}

void writeFile(const std::filesystem::path& path,
               const std::vector<uint8_t>& bytes) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    assert(stream.good());
}

void writeText(const std::filesystem::path& path, std::string_view text) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
    assert(stream.good());
}

}  // namespace
int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-legacy32-runner-" + std::to_string(static_cast<long long>(::getpid())));
    const auto bundle = root / "Legacy32Exit.app";
    std::filesystem::create_directories(bundle);
    const auto executable = bundle / "Legacy32Exit";
    writeFile(executable, makeExecutable());

    Legacy32ApplicationRunConfig config;
    config.sourceBundlePath = bundle.string();
    config.sourceExecutablePath = executable.string();
    config.guestBundlePath = "/Applications/Legacy32Exit.app";
    config.guestExecutablePath = "/Applications/Legacy32Exit.app/Legacy32Exit";
    const auto catalog = root / "objc-abi.mosaicabi";
    writeText(catalog, "MOSAIC-OBJC-ABI\t1\n"
                       "I\tNSString\tsubstringFromIndex:\t@12@0:4I8\n");
    config.objectiveCAbiCatalogPath = catalog.string();
    config.tickBudget = 1000U;

    Legacy32ApplicationRunResult result;
    const auto status = Legacy32ApplicationRunner::run(config, result);
    assert(status);
    assert(result.exited);
    assert(result.exitCode == 42);
    assert(result.loadedImageCount == 1U);
    assert(result.platformImportCount == 0U);
    assert(result.objectiveCMethodCount == 1U);
    assert(result.ticksExecuted > 0U);

    const auto mainBundle = root / "Legacy32Main.app";
    std::filesystem::create_directories(mainBundle);
    const auto mainExecutable = mainBundle / "Legacy32Main";
    writeFile(mainExecutable, makeMainArgumentExecutable());
    Legacy32ApplicationRunConfig mainConfig = config;
    mainConfig.sourceBundlePath = mainBundle.string();
    mainConfig.sourceExecutablePath = mainExecutable.string();
    mainConfig.guestBundlePath = "/Applications/Legacy32Main.app";
    mainConfig.guestExecutablePath = "/Applications/Legacy32Main.app/Legacy32Main";
    mainConfig.arguments = {"Zebra"};
    Legacy32ApplicationRunResult mainResult;
    const auto mainStatus = Legacy32ApplicationRunner::run(mainConfig, mainResult);
    assert(mainStatus);
    assert(mainResult.exited);
    assert(mainResult.exitCode == 92);

    const auto malformedCatalog = root / "bad-objc-abi.mosaicabi";
    writeText(malformedCatalog, "MOSAIC-OBJC-ABI\t1\nI\tUIView\tbroken\t\n");
    config.objectiveCAbiCatalogPath = malformedCatalog.string();
    Legacy32ApplicationRunResult malformedResult;
    assert(!Legacy32ApplicationRunner::run(config, malformedResult));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
