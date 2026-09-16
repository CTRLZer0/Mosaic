/*
 * Mosaic — ARM32 Mach-O loader contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/loader/MachO32Inspector.h>
#include <mosaic/loader/MachO32FunctionStarts.h>
#include <mosaic/loader/MachO32ThreadState.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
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

std::vector<uint8_t> makeThin(uint32_t subtype,
                              uint32_t pc = 0x1080,
                              bool withFunctionStarts = false,
                              bool terminateFunctionStarts = true,
                              uint32_t cpsr = 0) {
    constexpr size_t kFileSize = 0x1000;
    constexpr uint32_t kSegmentCommandSize = 56;
    constexpr uint32_t kThreadCommandSize = 16 + 17 * 4;
    constexpr uint32_t kFunctionStartsCommandSize = 16;
    constexpr uint32_t kFunctionStartsOffset = 0x300;
    std::vector<uint8_t> bytes(kFileSize, 0);

    putLE32(bytes, 0, 0xfeedfaceU);
    putLE32(bytes, 4, 12);
    putLE32(bytes, 8, subtype);
    putLE32(bytes, 12, 2);
    putLE32(bytes, 16, withFunctionStarts ? 3U : 2U);
    putLE32(bytes, 20, kSegmentCommandSize + kThreadCommandSize +
                           (withFunctionStarts ? kFunctionStartsCommandSize : 0U));
    putLE32(bytes, 24, 0);

    const size_t segment = 28;
    putLE32(bytes, segment + 0, 1);
    putLE32(bytes, segment + 4, kSegmentCommandSize);
    const std::string name = "__TEXT";
    for (size_t i = 0; i < name.size(); ++i) bytes[segment + 8 + i] = name[i];
    putLE32(bytes, segment + 24, 0x1000);
    putLE32(bytes, segment + 28, 0x1000);
    putLE32(bytes, segment + 32, 0);
    putLE32(bytes, segment + 36, 0x1000);
    putLE32(bytes, segment + 40, 7);
    putLE32(bytes, segment + 44, 5);
    putLE32(bytes, segment + 48, 0);
    putLE32(bytes, segment + 52, 0);

    const size_t thread = segment + kSegmentCommandSize;
    putLE32(bytes, thread + 0, 5);
    putLE32(bytes, thread + 4, kThreadCommandSize);
    putLE32(bytes, thread + 8, 1);
    putLE32(bytes, thread + 12, 17);
    putLE32(bytes, thread + 16 + 13 * 4, 0x2FFFE000U); // SP
    putLE32(bytes, thread + 16 + 14 * 4, 0x12345678U); // LR
    putLE32(bytes, thread + 16 + 15 * 4, pc);
    putLE32(bytes, thread + 16 + 16 * 4, cpsr);

    if (withFunctionStarts) {
        const size_t starts = thread + kThreadCommandSize;
        putLE32(bytes, starts + 0, 0x26U);
        putLE32(bytes, starts + 4, kFunctionStartsCommandSize);
        putLE32(bytes, starts + 8, kFunctionStartsOffset);
        putLE32(bytes, starts + 12, terminateFunctionStarts ? 3U : 2U);

        // __TEXT+0x10 = 0x1010 ARM. The next encoded address is 0x1021:
        // delta 0x11 and low bit 1 mark canonical Thumb entry 0x1020.
        bytes[kFunctionStartsOffset + 0] = 0x10U;
        bytes[kFunctionStartsOffset + 1] = 0x11U;
        if (terminateFunctionStarts) bytes[kFunctionStartsOffset + 2] = 0x00U;
    }
    return bytes;
}

std::vector<uint8_t> makeMainThin(bool thumb) {
    constexpr uint32_t kSegmentCommandSize = 56U;
    constexpr uint32_t kMainCommandSize = 24U;
    auto bytes = makeThin(9U);
    putLE32(bytes, 16U, 2U);
    putLE32(bytes, 20U, kSegmentCommandSize + kMainCommandSize);
    const size_t main = 28U + kSegmentCommandSize;
    putLE32(bytes, main + 0U, 0x80000028U); // LC_MAIN
    putLE32(bytes, main + 4U, kMainCommandSize);
    putLE32(bytes, main + 8U, 0x80U | (thumb ? 1U : 0U));
    putLE32(bytes, main + 12U, 0U);
    putLE32(bytes, main + 16U, 0U);
    putLE32(bytes, main + 20U, 0U);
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
    assert(mosaic::loader::MachO32FunctionStarts::decode(thinPath.string(), info));
    assert(info.functionStarts.empty());

    std::optional<mosaic::loader::Arm32InitialThreadState> initialState;
    assert(mosaic::loader::MachO32ThreadState::decode(thinPath.string(), info, initialState));
    assert(initialState.has_value());
    assert(initialState->pc == 0x1080U);
    assert(!initialState->thumb());
    assert(initialState->sp == 0x2FFFE000U);
    assert(initialState->lr == 0x12345678U);

    const auto mainThumbPath = root / "thin-armv7-main-thumb";
    writeFile(mainThumbPath, makeMainThin(true));
    info = {};
    assert(inspector.inspectImage(mainThumbPath.string(), info));
    assert(info.entryPointOffset.has_value() && *info.entryPointOffset == 0x81U);
    assert(info.entryPointStackSize.has_value() && *info.entryPointStackSize == 0U);
    assert((*info.entryPointOffset & 1U) != 0U);
    initialState.reset();
    assert(mosaic::loader::MachO32ThreadState::decode(
        mainThumbPath.string(), info, initialState));
    assert(!initialState.has_value());

    const auto mainArmPath = root / "thin-armv7-main-arm";
    writeFile(mainArmPath, makeMainThin(false));
    info = {};
    assert(inspector.inspectImage(mainArmPath.string(), info));
    assert(info.entryPointOffset.has_value() && *info.entryPointOffset == 0x80U);
    assert((*info.entryPointOffset & 1U) == 0U);

    // Accept the historical low-bit Thumb marker and normalize it into CPSR.T.
    const auto thumbThreadPath = root / "thin-armv7-thumb-thread";
    writeFile(thumbThreadPath, makeThin(9, 0x1081U, false, true, 0));
    info = {};
    assert(inspector.inspectImage(thumbThreadPath.string(), info));
    initialState.reset();
    assert(mosaic::loader::MachO32ThreadState::decode(
        thumbThreadPath.string(), info, initialState));
    assert(initialState.has_value());
    assert(initialState->pc == 0x1080U);
    assert(initialState->thumb());
    assert((initialState->cpsr & (1U << 5U)) != 0);

    const auto startsPath = root / "thin-armv7-function-starts";
    writeFile(startsPath, makeThin(9, 0x1080, true));
    info = {};
    assert(inspector.inspectImage(startsPath.string(), info));
    assert(mosaic::loader::MachO32FunctionStarts::decode(startsPath.string(), info));
    assert(info.functionStartsData.has_value());
    assert(info.functionStartsData->fileOffset == 0x300U);
    assert(info.functionStarts.size() == 2U);
    assert(info.functionStarts[0].address == 0x1010U);
    assert(!info.functionStarts[0].thumb);
    assert(info.functionStarts[1].address == 0x1020U);
    assert(info.functionStarts[1].thumb);

    const auto armv7s = makeThin(11, 0x1090);
    const auto armv7 = makeThin(9, 0x1080, true);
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
    assert(mosaic::loader::MachO32FunctionStarts::decode(fatPath.string(), info));
    assert(info.functionStarts.size() == 2U);
    assert(info.functionStarts[1].address == 0x1020U && info.functionStarts[1].thumb);
    initialState.reset();
    assert(mosaic::loader::MachO32ThreadState::decode(fatPath.string(), info, initialState));
    assert(initialState.has_value() && initialState->pc == 0x1080U);

    const auto malformedPath = root / "bad-entry";
    writeFile(malformedPath, makeThin(9, 0x50000000));
    info = {};
    assert(!inspector.inspectImage(malformedPath.string(), info));

    const auto badStartsPath = root / "bad-function-starts";
    writeFile(badStartsPath, makeThin(9, 0x1080, true, false));
    info = {};
    assert(inspector.inspectImage(badStartsPath.string(), info));
    assert(!mosaic::loader::MachO32FunctionStarts::decode(badStartsPath.string(), info));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
