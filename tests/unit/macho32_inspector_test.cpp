/*
 * Mosaic — ARM32 Mach-O loader contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachO32Inspector.h>

#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>

namespace {

void putLE32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset + 0] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3] = static_cast<uint8_t>(value >> 24U);
}

void putBE32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset + 0] = static_cast<uint8_t>(value >> 24U);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 2] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 3] = static_cast<uint8_t>(value);
}

std::vector<uint8_t> makeThin(uint32_t subtype, uint32_t pc = 0x1080) {
    constexpr size_t kFileSize = 0x1000;
    constexpr uint32_t kSegmentCommandSize = 56;
    constexpr uint32_t kThreadCommandSize = 16 + 17 * 4;
    std::vector<uint8_t> bytes(kFileSize, 0);

    // mach_header (32-bit little endian)
    putLE32(bytes, 0, 0xfeedfaceU);
    putLE32(bytes, 4, 12);            // CPU_TYPE_ARM
    putLE32(bytes, 8, subtype);
    putLE32(bytes, 12, 2);            // MH_EXECUTE
    putLE32(bytes, 16, 2);            // ncmds
    putLE32(bytes, 20, kSegmentCommandSize + kThreadCommandSize);
    putLE32(bytes, 24, 0);

    // LC_SEGMENT __TEXT: fileoff 0 maps to vmaddr 0x1000.
    const size_t segment = 28;
    putLE32(bytes, segment + 0, 1);
    putLE32(bytes, segment + 4, kSegmentCommandSize);
    const std::string name = "__TEXT";
    for (size_t i = 0; i < name.size(); ++i) bytes[segment + 8 + i] = name[i];
    putLE32(bytes, segment + 24, 0x1000);
    putLE32(bytes, segment + 28, 0x1000);
    putLE32(bytes, segment + 32, 0);
    putLE32(bytes, segment + 36, 0x1000);
    putLE32(bytes, segment + 40, 7);   // maxprot rwx
    putLE32(bytes, segment + 44, 5);   // initprot r-x
    putLE32(bytes, segment + 48, 0);   // nsects
    putLE32(bytes, segment + 52, 0);

    // LC_UNIXTHREAD, ARM_THREAD_STATE. PC is state word 15.
    const size_t thread = segment + kSegmentCommandSize;
    putLE32(bytes, thread + 0, 5);
    putLE32(bytes, thread + 4, kThreadCommandSize);
    putLE32(bytes, thread + 8, 1);     // ARM_THREAD_STATE
    putLE32(bytes, thread + 12, 17);
    putLE32(bytes, thread + 16 + 15 * 4, pc);
    return bytes;
}

void writeFile(const std::filesystem::path& path, const std::vector<uint8_t>& bytes) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
}

}  // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-macho32-" + std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);

    mosaic::loader::MachO32Inspector inspector;
    mosaic::loader::ImageInfo info;

    const auto thinPath = root / "thin-armv7";
    writeFile(thinPath, makeThin(9));
    assert(inspector.inspectImage(thinPath.string(), info));
    assert(info.architecture == mosaic::loader::Architecture::Armv7);
    assert(info.type == mosaic::loader::ImageType::Executable);
    assert(info.entryPointOffset.has_value());
    assert(*info.entryPointOffset == 0x80);
    assert(info.segments.size() == 1);

    // FAT deliberately lists armv7s first. The inspector must prefer armv7.
    const auto armv7s = makeThin(11, 0x1090);
    const auto armv7 = makeThin(9, 0x1080);
    std::vector<uint8_t> fat(0x2100, 0);
    putBE32(fat, 0, 0xcafebabeU);
    putBE32(fat, 4, 2);

    putBE32(fat, 8, 12);
    putBE32(fat, 12, 11);
    putBE32(fat, 16, 0x100);
    putBE32(fat, 20, static_cast<uint32_t>(armv7s.size()));
    putBE32(fat, 24, 12);

    putBE32(fat, 28, 12);
    putBE32(fat, 32, 9);
    putBE32(fat, 36, 0x1100);
    putBE32(fat, 40, static_cast<uint32_t>(armv7.size()));
    putBE32(fat, 44, 12);

    std::copy(armv7s.begin(), armv7s.end(), fat.begin() + 0x100);
    std::copy(armv7.begin(), armv7.end(), fat.begin() + 0x1100);

    const auto fatPath = root / "fat-armv7";
    writeFile(fatPath, fat);
    info = {};
    assert(inspector.inspectImage(fatPath.string(), info));
    assert(info.architecture == mosaic::loader::Architecture::Armv7);
    assert(info.sliceOffset == 0x1100);
    assert(info.entryPointOffset.has_value() && *info.entryPointOffset == 0x80);

    // A thread PC outside file-backed segments must be rejected.
    const auto malformedPath = root / "bad-entry";
    writeFile(malformedPath, makeThin(9, 0x50000000));
    info = {};
    assert(!inspector.inspectImage(malformedPath.string(), info));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
