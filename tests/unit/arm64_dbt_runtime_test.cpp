/*
 * Mosaic — Windows x64 ARM64 Mach-O runtime integration test.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/platform/Process.h>
#include <mosaic/runtime/ApplicationRuntime.h>

#include <mach-o/loader.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {
constexpr uint32_t kLcDyldInfoOnly = 0x80000022U;
constexpr uint64_t kImageBase = 0x100000000ULL;
constexpr size_t kImageSize = 0x1000;
constexpr size_t kEntryOffset = 0x200;
constexpr size_t kImportPointerOffset = 0x300;
constexpr size_t kBindStreamOffset = 0x380;
struct DyldInfoCommand {
    uint32_t cmd = kLcDyldInfoOnly;
    uint32_t cmdsize = sizeof(DyldInfoCommand);
    uint32_t rebaseOff = 0, rebaseSize = 0;
    uint32_t bindOff = 0, bindSize = 0;
    uint32_t weakBindOff = 0, weakBindSize = 0;
    uint32_t lazyBindOff = 0, lazyBindSize = 0;
    uint32_t exportOff = 0, exportSize = 0;
};
static_assert(sizeof(DyldInfoCommand) == 48);

std::vector<uint8_t> makeExecutable() {
    std::vector<uint8_t> bytes(kImageSize, 0);
    auto* header = reinterpret_cast<mach_header_64*>(bytes.data());
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->cpusubtype = 0;
    header->filetype = MH_EXECUTE;
    header->ncmds = 3;
    header->sizeofcmds = sizeof(segment_command_64) +
                         sizeof(entry_point_command) + sizeof(DyldInfoCommand);
    auto* segment = reinterpret_cast<segment_command_64*>(
        bytes.data() + sizeof(mach_header_64));
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = sizeof(segment_command_64);
    std::memcpy(segment->segname, "__TEXT", 6);
    segment->vmaddr = kImageBase;
    segment->vmsize = kImageSize;
    segment->fileoff = 0;
    segment->filesize = kImageSize;
    segment->maxprot = 5;  // VM_PROT_READ | VM_PROT_EXECUTE
    segment->initprot = 5;

    auto* mainCommand = reinterpret_cast<entry_point_command*>(
        reinterpret_cast<uint8_t*>(segment) + sizeof(segment_command_64));
    mainCommand->cmd = LC_MAIN;
    mainCommand->cmdsize = sizeof(entry_point_command);
    mainCommand->entryoff = kEntryOffset;
    mainCommand->stacksize = 8U * 1024U * 1024U;
    auto* dyld = reinterpret_cast<DyldInfoCommand*>(
        reinterpret_cast<uint8_t*>(mainCommand) + sizeof(entry_point_command));
    *dyld = {};

    constexpr uint32_t movW0_42 = 0x52800540U;
    constexpr uint32_t ret = 0xD65F03C0U;
    std::memcpy(bytes.data() + kEntryOffset, &movW0_42, sizeof(movW0_42));
    std::memcpy(bytes.data() + kEntryOffset + 4, &ret, sizeof(ret));
    return bytes;
}


std::vector<uint8_t> makeImportedExecutable() {
    auto bytes = makeExecutable();
    auto* segment = reinterpret_cast<segment_command_64*>(
        bytes.data() + sizeof(mach_header_64));
    auto* mainCommand = reinterpret_cast<entry_point_command*>(
        reinterpret_cast<uint8_t*>(segment) + sizeof(segment_command_64));
    auto* dyld = reinterpret_cast<DyldInfoCommand*>(
        reinterpret_cast<uint8_t*>(mainCommand) + sizeof(entry_point_command));

    const std::array<uint8_t, 20> bindStream{
        0x40, 'm','o','s','a','i','c','_','t','e','s','t','_','a','d','d',0,
        0x70, 0x80, 0x06
    };
    std::memcpy(bytes.data() + kBindStreamOffset, bindStream.data(), bindStream.size());
    bytes[kBindStreamOffset + bindStream.size()] = 0x90;
    bytes[kBindStreamOffset + bindStream.size() + 1] = 0x00;
    dyld->bindOff = static_cast<uint32_t>(kBindStreamOffset);
    dyld->bindSize = static_cast<uint32_t>(bindStream.size() + 2);

    const std::array<uint32_t, 7> code{
        0x58000810U,  // ldr x16, literal at +0x100
        0xAA1E03F3U,  // mov x19, x30 (preserve caller LR)
        0x52800280U,  // mov w0, #20
        0x528002C1U,  // mov w1, #22
        0xD63F0200U,  // blr x16
        0xAA1303FEU,  // mov x30, x19
        0xD65F03C0U,  // ret
    };
    std::memcpy(bytes.data() + kEntryOffset, code.data(), sizeof(code));
    return bytes;
}

std::vector<uint8_t> makeDataImportedExecutable() {
    auto bytes = makeExecutable();
    auto* segment = reinterpret_cast<segment_command_64*>(
        bytes.data() + sizeof(mach_header_64));
    auto* mainCommand = reinterpret_cast<entry_point_command*>(
        reinterpret_cast<uint8_t*>(segment) + sizeof(segment_command_64));
    auto* dyld = reinterpret_cast<DyldInfoCommand*>(
        reinterpret_cast<uint8_t*>(mainCommand) + sizeof(entry_point_command));

    const std::array<uint8_t, 21> bindStream{
        0x40, 'm','o','s','a','i','c','_','t','e','s','t','_','d','a','t','a',0,
        0x70, 0x80, 0x06
    };
    std::memcpy(bytes.data() + kBindStreamOffset, bindStream.data(), bindStream.size());
    bytes[kBindStreamOffset + bindStream.size()] = 0x90;
    bytes[kBindStreamOffset + bindStream.size() + 1] = 0x00;
    dyld->bindOff = static_cast<uint32_t>(kBindStreamOffset);
    dyld->bindSize = static_cast<uint32_t>(bindStream.size() + 2);

    const std::array<uint32_t, 3> code{
        0x58000810U,  // ldr x16, literal at +0x100
        0xB9400200U,  // ldr w0, [x16]
        0xD65F03C0U,  // ret
    };
    std::memcpy(bytes.data() + kEntryOffset, code.data(), sizeof(code));
    return bytes;
}

uint64_t rawHostAdd(uint64_t left, uint64_t right) {
    return left + right;
}

void writeBinary(const std::filesystem::path& path,
                 const std::vector<uint8_t>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    require(static_cast<bool>(out), "fixture executable can be created");
    out.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(out), "fixture executable can be written");
}
std::filesystem::path makeBundle(bool imported = false, bool data = false) {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-arm64-dbt-runtime-" +
         std::to_string(mosaic::platform::currentProcessId()) + ".app");
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    const auto contents = root / "Contents";
    const auto macos = contents / "MacOS";
    std::filesystem::create_directories(macos);

    constexpr const char* plist = R"PLIST(<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
<key>CFBundleIdentifier</key><string>dev.mosaic.arm64-dbt-runtime</string>
<key>CFBundleExecutable</key><string>Arm64RuntimeFixture</string>
<key>CFBundleName</key><string>ARM64 DBT Runtime Fixture</string>
<key>CFBundleShortVersionString</key><string>1.0</string>
</dict></plist>)PLIST";
    {
        std::ofstream info(contents / "Info.plist", std::ios::binary | std::ios::trunc);
        require(static_cast<bool>(info), "fixture Info.plist can be created");
        info << plist;
    }
    writeBinary(macos / "Arm64RuntimeFixture",
                data ? makeDataImportedExecutable()
                     : (imported ? makeImportedExecutable() : makeExecutable()));
    return root;
}

}  // namespace

int main(int argc, char** argv) try {
    const std::string_view mode = argc > 1 ? std::string_view(argv[1]) : std::string_view{};
    const bool importedOnly = mode == "--imported";
    const bool dataOnly = mode == "--data";
    const bool rawHostOnly = mode == "--raw-host";
    std::error_code ignored;
    const auto bundle = makeBundle(importedOnly || rawHostOnly, dataOnly);
    mosaic::runtime::ApplicationRuntime runtime;
    static uint32_t dataValue = 42;
    if (importedOnly) {
        runtime.registerCompatibilityHostCall(
            "mosaic_test_add", [](auto& registers) {
                registers[0] += registers[1];
                return mosaic::core::Status::ok();
            });
    } else if (dataOnly) {
        runtime.registerCompatibilityDataSymbol(
            "mosaic_test_data", reinterpret_cast<uint64_t>(&dataValue), sizeof(dataValue));
    } else if (rawHostOnly) {
        runtime.registerCompatibilitySymbol(
            "mosaic_test_add", reinterpret_cast<uint64_t>(&rawHostAdd));
    }
    mosaic::runtime::ExecutionResult result;
    const auto status = runtime.executeMain(bundle.string(), {}, result);
    std::filesystem::remove_all(bundle, ignored);
    if (rawHostOnly) {
        require(!status, "raw host function address must be rejected under ARM64 DBT");
        require(status.message.find("untyped") != std::string::npos,
                "raw host function rejection explains that a typed bridge is required");
        return 0;
    }
    require(static_cast<bool>(status), status.message);
    if (importedOnly) {
        require(result.fixupCount == 1,
                "legacy dyld import is bound through the ARM64 host-call trampoline");
        require(result.exitCode == 42,
                "imported host call returns through Dynarmic with X0=42");
    } else if (dataOnly) {
        require(result.fixupCount == 1,
                "legacy dyld data import is bound through the typed data registry");
        require(result.exitCode == 42,
                "ARM64 guest reads host-backed compatibility data through Dynarmic");
    } else {
        require(result.exitCode == 42,
                "Mach-O LC_MAIN executes through Dynarmic and returns W0=42");
    }
    return 0;
} catch (const std::exception& exception) {
    std::cerr << exception.what() << '\n';
    return 1;
}
