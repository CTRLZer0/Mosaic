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
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "TestSupport.h"

namespace {
constexpr uint32_t kLcDyldInfoOnly = 0x80000022U;
constexpr uint32_t kLcRpath = 0x8000001cU;
constexpr uint64_t kImageBase = 0x100000000ULL;
constexpr size_t kImageSize = 0x1000;
constexpr size_t kEntryOffset = 0x200;
constexpr size_t kImportPointerOffset = 0x300;
constexpr size_t kDynamicDlsymPointerOffset = kImportPointerOffset + sizeof(uint64_t);
constexpr size_t kBindStreamOffset = 0x380;
constexpr size_t kDynamicPathOffset = 0x400;
constexpr size_t kDynamicSymbolOffset = 0x430;
constexpr size_t kDynamicExportTrieOffset = 0x500;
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

struct RPathCommand {
    uint32_t cmd = kLcRpath;
    uint32_t cmdsize = sizeof(RPathCommand);
    uint32_t path = sizeof(RPathCommand);
};
static_assert(sizeof(RPathCommand) == 12);

void write64(std::span<uint8_t> bytes, size_t offset, uint64_t value) {
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

void appendULEB(std::vector<uint8_t>& out, uint64_t value) {
    do {
        uint8_t byte = static_cast<uint8_t>(value & 0x7fU);
        value >>= 7U;
        if (value != 0) byte |= 0x80U;
        out.push_back(byte);
    } while (value != 0);
}


size_t alignLoadCommand(size_t size) {
    return (size + 7U) & ~size_t{7U};
}

size_t writeDylibCommand(std::vector<uint8_t>& bytes, size_t offset,
                         uint32_t command, std::string_view name) {
    const size_t commandSize = alignLoadCommand(sizeof(dylib_command) + name.size() + 1U);
    auto* dylib = reinterpret_cast<dylib_command*>(bytes.data() + offset);
    std::memset(dylib, 0, commandSize);
    dylib->cmd = command;
    dylib->cmdsize = static_cast<uint32_t>(commandSize);
    dylib->dylib.name.offset = sizeof(dylib_command);
    std::memcpy(bytes.data() + offset + sizeof(dylib_command), name.data(), name.size());
    return commandSize;
}

size_t writeRPathCommand(std::vector<uint8_t>& bytes, size_t offset,
                         std::string_view path) {
    const size_t commandSize = alignLoadCommand(sizeof(RPathCommand) + path.size() + 1U);
    auto* command = reinterpret_cast<RPathCommand*>(bytes.data() + offset);
    std::memset(command, 0, commandSize);
    command->cmd = kLcRpath;
    command->cmdsize = static_cast<uint32_t>(commandSize);
    command->path = sizeof(RPathCommand);
    std::memcpy(bytes.data() + offset + sizeof(RPathCommand), path.data(), path.size());
    return commandSize;
}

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


std::vector<uint8_t> makeDynamicLoadingExecutable() {
    std::vector<uint8_t> bytes(kImageSize, 0);
    auto* header = reinterpret_cast<mach_header_64*>(bytes.data());
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->filetype = MH_EXECUTE;

    auto* segment = reinterpret_cast<segment_command_64*>(header + 1);
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = sizeof(segment_command_64);
    std::memcpy(segment->segname, "__TEXT", 6);

    segment->vmaddr = kImageBase;
    segment->vmsize = kImageSize;
    segment->fileoff = 0;
    segment->filesize = kImageSize;
    segment->maxprot = 5;
    segment->initprot = 5;

    size_t cursor = sizeof(mach_header_64) + sizeof(segment_command_64);
    auto* mainCommand = reinterpret_cast<entry_point_command*>(bytes.data() + cursor);
    mainCommand->cmd = LC_MAIN;
    mainCommand->cmdsize = sizeof(entry_point_command);
    mainCommand->entryoff = kEntryOffset;
    mainCommand->stacksize = 8U * 1024U * 1024U;
    cursor += sizeof(entry_point_command);
    auto* dyld = reinterpret_cast<DyldInfoCommand*>(bytes.data() + cursor);
    *dyld = {};
    cursor += sizeof(DyldInfoCommand);
    cursor += writeDylibCommand(bytes, cursor, LC_LOAD_DYLIB,
                                "/usr/lib/libSystem.B.dylib");
    cursor += writeRPathCommand(bytes, cursor,
                                "@executable_path/../Frameworks");
    header->ncmds = 5;
    header->sizeofcmds = static_cast<uint32_t>(cursor - sizeof(mach_header_64));

    std::vector<uint8_t> bindStream{0x11, 0x40};
    constexpr char dlopenSymbol[] = "_dlopen";
    bindStream.insert(bindStream.end(), dlopenSymbol, dlopenSymbol + sizeof(dlopenSymbol));
    bindStream.push_back(0x70);
    appendULEB(bindStream, kImportPointerOffset);
    bindStream.push_back(0x90);
    bindStream.push_back(0x40);
    constexpr char dlsymSymbol[] = "_dlsym";
    bindStream.insert(bindStream.end(), dlsymSymbol, dlsymSymbol + sizeof(dlsymSymbol));
    bindStream.push_back(0x70);
    appendULEB(bindStream, kDynamicDlsymPointerOffset);
    bindStream.push_back(0x90);
    bindStream.push_back(0x00);
    std::memcpy(bytes.data() + kBindStreamOffset, bindStream.data(), bindStream.size());
    dyld->bindOff = static_cast<uint32_t>(kBindStreamOffset);
    dyld->bindSize = static_cast<uint32_t>(bindStream.size());

    const std::array<uint32_t, 13> code{
        0x10001000U, 0x52800021U, 0x580007D0U, 0xAA1E03F3U,
        0xD63F0200U, 0xAA0003F4U, 0xAA1403E0U, 0x100010A1U,
        0x58000750U, 0xD63F0200U, 0xD63F0000U, 0xAA1303FEU,
        0xD65F03C0U,
    };
    std::memcpy(bytes.data() + kEntryOffset, code.data(), sizeof(code));

    constexpr char dynamicPath[] = "@rpath/libDynamicFixture.dylib";
    constexpr char dynamicSymbol[] = "mosaic_dynamic_answer";
    std::memcpy(bytes.data() + kDynamicPathOffset, dynamicPath, sizeof(dynamicPath));
    std::memcpy(bytes.data() + kDynamicSymbolOffset, dynamicSymbol, sizeof(dynamicSymbol));
    return bytes;
}

std::vector<uint8_t> makeDynamicFixtureDylib() {
    std::vector<uint8_t> bytes(kImageSize, 0);
    auto* header = reinterpret_cast<mach_header_64*>(bytes.data());
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->filetype = MH_DYLIB;

    auto* segment = reinterpret_cast<segment_command_64*>(header + 1);
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = sizeof(segment_command_64);
    std::memcpy(segment->segname, "__TEXT", 6);
    segment->vmaddr = kImageBase;
    segment->vmsize = kImageSize;
    segment->fileoff = 0;
    segment->filesize = kImageSize;
    segment->maxprot = 5;
    segment->initprot = 5;

    size_t cursor = sizeof(mach_header_64) + sizeof(segment_command_64);
    cursor += writeDylibCommand(bytes, cursor, LC_ID_DYLIB,
                                "@rpath/libDynamicFixture.dylib");
    auto* dyld = reinterpret_cast<DyldInfoCommand*>(bytes.data() + cursor);
    *dyld = {};
    cursor += sizeof(DyldInfoCommand);
    header->ncmds = 3;
    header->sizeofcmds = static_cast<uint32_t>(cursor - sizeof(mach_header_64));

    constexpr uint32_t movW0_42 = 0x52800540U;
    constexpr uint32_t ret = 0xD65F03C0U;
    std::memcpy(bytes.data() + kEntryOffset, &movW0_42, sizeof(movW0_42));
    std::memcpy(bytes.data() + kEntryOffset + 4, &ret, sizeof(ret));

    constexpr std::string_view exportName = "_mosaic_dynamic_answer";
    std::vector<uint8_t> trie{0x00, 0x01};
    trie.insert(trie.end(), exportName.begin(), exportName.end());
    trie.push_back(0x00);
    const size_t childOffset = trie.size() + 1U;
    require(childOffset < 0x80, "dynamic fixture export trie child offset fits one ULEB byte");
    trie.push_back(static_cast<uint8_t>(childOffset));
    std::vector<uint8_t> terminal{0x00};
    appendULEB(terminal, kEntryOffset);
    trie.push_back(static_cast<uint8_t>(terminal.size()));
    trie.insert(trie.end(), terminal.begin(), terminal.end());
    trie.push_back(0x00);

    std::memcpy(bytes.data() + kDynamicExportTrieOffset, trie.data(), trie.size());
    dyld->exportOff = static_cast<uint32_t>(kDynamicExportTrieOffset);
    dyld->exportSize = static_cast<uint32_t>(trie.size());
    return bytes;
}

std::vector<uint8_t> makeObjCMessageExecutable() {
    std::vector<uint8_t> bytes(kImageSize, 0);
    auto* header = reinterpret_cast<mach_header_64*>(bytes.data());
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->cpusubtype = 0;
    header->filetype = MH_EXECUTE;
    header->ncmds = 3;
    header->sizeofcmds = sizeof(segment_command_64) + 2 * sizeof(section_64) +
                         sizeof(entry_point_command) + sizeof(DyldInfoCommand);

    auto* segment = reinterpret_cast<segment_command_64*>(
        bytes.data() + sizeof(mach_header_64));
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = sizeof(segment_command_64) + 2 * sizeof(section_64);
    std::memcpy(segment->segname, "__TEXT", 6);
    segment->vmaddr = kImageBase;
    segment->vmsize = kImageSize;
    segment->fileoff = 0;
    segment->filesize = kImageSize;
    segment->maxprot = 5;
    segment->initprot = 5;
    segment->nsects = 2;
    auto* classList = reinterpret_cast<section_64*>(
        reinterpret_cast<uint8_t*>(segment) + sizeof(*segment));
    std::memcpy(classList->sectname, "__objc_classlist", 16);
    std::memcpy(classList->segname, "__TEXT", 6);
    classList->addr = kImageBase + 0x400;
    classList->size = 8;
    classList->offset = 0x400;
    auto* selRefs = classList + 1;
    std::memcpy(selRefs->sectname, "__objc_selrefs", 14);
    std::memcpy(selRefs->segname, "__TEXT", 6);
    selRefs->addr = kImageBase + 0x408;
    selRefs->size = 8;
    selRefs->offset = 0x408;

    auto* mainCommand = reinterpret_cast<entry_point_command*>(selRefs + 1);
    mainCommand->cmd = LC_MAIN;
    mainCommand->cmdsize = sizeof(entry_point_command);
    mainCommand->entryoff = kEntryOffset;
    mainCommand->stacksize = 8U * 1024U * 1024U;
    auto* dyld = reinterpret_cast<DyldInfoCommand*>(
        reinterpret_cast<uint8_t*>(mainCommand) + sizeof(*mainCommand));
    *dyld = {};

    constexpr size_t kClass = 0x500;
    constexpr size_t kMeta = 0x540;
    constexpr size_t kClassRO = 0x580;
    constexpr size_t kMetaRO = 0x5d0;
    constexpr size_t kMethods = 0x620;
    constexpr size_t kClassName = 0x700;
    constexpr size_t kSelectorName = 0x720;
    constexpr size_t kTypes = 0x730;
    constexpr size_t kObject = 0x780;
    constexpr size_t kImp = 0x800;
    constexpr size_t kRebaseStream = 0xd00;
    constexpr size_t kBindStream = 0xe00;

    write64(bytes, 0x400, kImageBase + kClass);
    write64(bytes, 0x408, kImageBase + kSelectorName);
    write64(bytes, kClass + 0, kImageBase + kMeta);
    write64(bytes, kClass + 8, 0);
    write64(bytes, kClass + 32, kImageBase + kClassRO);
    write64(bytes, kMeta + 32, kImageBase + kMetaRO);
    write64(bytes, kClassRO + 24, kImageBase + kClassName);
    write64(bytes, kClassRO + 32, kImageBase + kMethods);
    write64(bytes, kMetaRO + 24, kImageBase + kClassName);
    write64(bytes, kMethods + 8, kImageBase + kSelectorName);
    write64(bytes, kMethods + 16, kImageBase + kTypes);
    write64(bytes, kMethods + 24, kImageBase + kImp);
    write64(bytes, kObject, kImageBase + kClass);
    const uint32_t methodEntrySize = 24;
    const uint32_t methodCount = 1;
    std::memcpy(bytes.data() + kMethods, &methodEntrySize, sizeof(methodEntrySize));
    std::memcpy(bytes.data() + kMethods + 4, &methodCount, sizeof(methodCount));

    constexpr char className[] = "MosaicDBTObject";
    constexpr char selectorName[] = "answer";
    constexpr char types[] = "Q@:";
    std::memcpy(bytes.data() + kClassName, className, sizeof(className));
    std::memcpy(bytes.data() + kSelectorName, selectorName, sizeof(selectorName));
    std::memcpy(bytes.data() + kTypes, types, sizeof(types));

    const std::array<uint32_t, 2> impCode{
        0x52800540U,  // mov w0, #42
        0xD65F03C0U,  // ret
    };
    std::memcpy(bytes.data() + kImp, impCode.data(), sizeof(impCode));

    const std::array<uint32_t, 7> mainCode{
        0x10002C00U,  // adr x0, object at +0x580
        0x10001029U,  // adr x9, __objc_selrefs at +0x204
        0xF9400121U,  // ldr x1, [x9]
        0x580007B0U,  // ldr x16, import pointer at 0x300
        0xAA1E03F3U,  // mov x19, x30
        0xD63F0200U,  // blr x16
        0xAA1303FEU,  // mov x30, x19
    };
    std::memcpy(bytes.data() + kEntryOffset, mainCode.data(), sizeof(mainCode));
    constexpr uint32_t ret = 0xD65F03C0U;
    std::memcpy(bytes.data() + kEntryOffset + sizeof(mainCode), &ret, sizeof(ret));

    const std::array<uint64_t, 12> rebases{
        0x400, 0x408, 0x500, 0x520, 0x560, 0x598,
        0x5a0, 0x5e8, 0x628, 0x630, 0x638, 0x780,
    };
    std::vector<uint8_t> rebaseStream;
    for (const uint64_t offset : rebases) {
        rebaseStream.push_back(0x20);  // SET_SEGMENT_AND_OFFSET_ULEB, segment 0
        appendULEB(rebaseStream, offset);
        rebaseStream.push_back(0x51);  // DO_REBASE_IMM_TIMES 1
    }
    rebaseStream.push_back(0x00);
    std::memcpy(bytes.data() + kRebaseStream, rebaseStream.data(), rebaseStream.size());
    dyld->rebaseOff = static_cast<uint32_t>(kRebaseStream);
    dyld->rebaseSize = static_cast<uint32_t>(rebaseStream.size());

    std::vector<uint8_t> bindStream{0x40};
    constexpr char symbol[] = "_objc_msgSend";
    bindStream.insert(bindStream.end(), symbol, symbol + sizeof(symbol));
    bindStream.push_back(0x70);  // SET_SEGMENT_AND_OFFSET_ULEB, segment 0
    appendULEB(bindStream, kImportPointerOffset);
    bindStream.push_back(0x90);  // DO_BIND
    bindStream.push_back(0x00);  // DONE
    std::memcpy(bytes.data() + kBindStream, bindStream.data(), bindStream.size());
    dyld->bindOff = static_cast<uint32_t>(kBindStream);
    dyld->bindSize = static_cast<uint32_t>(bindStream.size());
    return bytes;
}

std::vector<uint8_t> makeObjCSuperMessageExecutable() {
    std::vector<uint8_t> bytes(kImageSize, 0);
    auto* header = reinterpret_cast<mach_header_64*>(bytes.data());
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->cpusubtype = 0;
    header->filetype = MH_EXECUTE;
    header->ncmds = 3;
    header->sizeofcmds = sizeof(segment_command_64) + 2 * sizeof(section_64) +
                         sizeof(entry_point_command) + sizeof(DyldInfoCommand);

    auto* segment = reinterpret_cast<segment_command_64*>(
        bytes.data() + sizeof(mach_header_64));
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = sizeof(segment_command_64) + 2 * sizeof(section_64);
    std::memcpy(segment->segname, "__TEXT", 6);
    segment->vmaddr = kImageBase;
    segment->vmsize = kImageSize;
    segment->fileoff = 0;
    segment->filesize = kImageSize;
    segment->maxprot = 5;
    segment->initprot = 5;
    segment->nsects = 2;
    auto* classList = reinterpret_cast<section_64*>(
        reinterpret_cast<uint8_t*>(segment) + sizeof(*segment));
    std::memcpy(classList->sectname, "__objc_classlist", 16);
    std::memcpy(classList->segname, "__TEXT", 6);
    classList->addr = kImageBase + 0x400;
    classList->size = 16;
    classList->offset = 0x400;
    auto* selRefs = classList + 1;
    std::memcpy(selRefs->sectname, "__objc_selrefs", 14);
    std::memcpy(selRefs->segname, "__TEXT", 6);
    selRefs->addr = kImageBase + 0x410;
    selRefs->size = 8;
    selRefs->offset = 0x410;

    auto* mainCommand = reinterpret_cast<entry_point_command*>(selRefs + 1);
    mainCommand->cmd = LC_MAIN;
    mainCommand->cmdsize = sizeof(entry_point_command);
    mainCommand->entryoff = kEntryOffset;
    mainCommand->stacksize = 8U * 1024U * 1024U;
    auto* dyld = reinterpret_cast<DyldInfoCommand*>(
        reinterpret_cast<uint8_t*>(mainCommand) + sizeof(*mainCommand));
    *dyld = {};
    constexpr size_t kBaseClass = 0x500;
    constexpr size_t kBaseMeta = 0x540;
    constexpr size_t kBaseRO = 0x580;
    constexpr size_t kBaseMetaRO = 0x5d0;
    constexpr size_t kBaseMethods = 0x620;
    constexpr size_t kChildClass = 0x660;
    constexpr size_t kChildMeta = 0x6a0;
    constexpr size_t kChildRO = 0x6e0;
    constexpr size_t kChildMetaRO = 0x730;
    constexpr size_t kBaseName = 0x800;
    constexpr size_t kChildName = 0x820;
    constexpr size_t kSelectorName = 0x840;
    constexpr size_t kTypes = 0x850;
    constexpr size_t kObject = 0x880;
    constexpr size_t kSuper = 0x8a0;
    constexpr size_t kBaseImp = 0x900;
    constexpr size_t kRebaseStream = 0xd00;
    constexpr size_t kBindStream = 0xe00;

    write64(bytes, 0x400, kImageBase + kBaseClass);
    write64(bytes, 0x408, kImageBase + kChildClass);
    write64(bytes, 0x410, kImageBase + kSelectorName);
    write64(bytes, kBaseClass + 0, kImageBase + kBaseMeta);
    write64(bytes, kBaseClass + 32, kImageBase + kBaseRO);
    write64(bytes, kBaseMeta + 32, kImageBase + kBaseMetaRO);
    write64(bytes, kBaseRO + 24, kImageBase + kBaseName);
    write64(bytes, kBaseRO + 32, kImageBase + kBaseMethods);
    write64(bytes, kBaseMetaRO + 24, kImageBase + kBaseName);
    write64(bytes, kBaseMethods + 8, kImageBase + kSelectorName);
    write64(bytes, kBaseMethods + 16, kImageBase + kTypes);
    write64(bytes, kBaseMethods + 24, kImageBase + kBaseImp);

    write64(bytes, kChildClass + 0, kImageBase + kChildMeta);
    write64(bytes, kChildClass + 8, kImageBase + kBaseClass);
    write64(bytes, kChildClass + 32, kImageBase + kChildRO);
    write64(bytes, kChildMeta + 8, kImageBase + kBaseMeta);
    write64(bytes, kChildMeta + 32, kImageBase + kChildMetaRO);
    write64(bytes, kChildRO + 24, kImageBase + kChildName);
    write64(bytes, kChildMetaRO + 24, kImageBase + kChildName);

    write64(bytes, kObject, kImageBase + kChildClass);
    write64(bytes, kSuper, kImageBase + kObject);
    write64(bytes, kSuper + 8, kImageBase + kChildClass);
    const uint32_t methodEntrySize = 24;
    const uint32_t methodCount = 1;
    std::memcpy(bytes.data() + kBaseMethods, &methodEntrySize,
                sizeof(methodEntrySize));
    std::memcpy(bytes.data() + kBaseMethods + 4, &methodCount,
                sizeof(methodCount));

    constexpr char baseName[] = "MosaicDBTBase";
    constexpr char childName[] = "MosaicDBTChild";
    constexpr char selectorName[] = "answer";
    constexpr char types[] = "Q@:";
    std::memcpy(bytes.data() + kBaseName, baseName, sizeof(baseName));
    std::memcpy(bytes.data() + kChildName, childName, sizeof(childName));
    std::memcpy(bytes.data() + kSelectorName, selectorName,
                sizeof(selectorName));
    std::memcpy(bytes.data() + kTypes, types, sizeof(types));

    const std::array<uint32_t, 2> baseImpCode{
        0x52800540U,  // mov w0, #42
        0xD65F03C0U,  // ret
    };
    std::memcpy(bytes.data() + kBaseImp, baseImpCode.data(),
                sizeof(baseImpCode));
    const std::array<uint32_t, 8> mainCode{
        0x10003500U,  // adr x0, objc_super at +0x6a0
        0x10001069U,  // adr x9, __objc_selrefs at +0x20c
        0xF9400121U,  // ldr x1, [x9]
        0x580007B0U,  // ldr x16, import pointer at 0x300
        0xAA1E03F3U,  // mov x19, x30
        0xD63F0200U,  // blr x16
        0xAA1303FEU,  // mov x30, x19
        0xD65F03C0U,  // ret
    };
    std::memcpy(bytes.data() + kEntryOffset, mainCode.data(),
                sizeof(mainCode));

    const std::array<uint64_t, 21> rebases{
        0x400, 0x408, 0x410,
        0x500, 0x520, 0x560, 0x598, 0x5a0, 0x5e8,
        0x628, 0x630, 0x638,
        0x660, 0x668, 0x680, 0x6a8, 0x6c0, 0x6f8, 0x748,
        0x880, 0x8a0,
    };
    std::vector<uint8_t> rebaseStream;
    for (const uint64_t offset : rebases) {
        rebaseStream.push_back(0x20);
        appendULEB(rebaseStream, offset);
        rebaseStream.push_back(0x51);
    }
    rebaseStream.push_back(0x20);
    appendULEB(rebaseStream, kSuper + 8);
    rebaseStream.push_back(0x51);
    rebaseStream.push_back(0x00);
    std::memcpy(bytes.data() + kRebaseStream, rebaseStream.data(),
                rebaseStream.size());
    dyld->rebaseOff = static_cast<uint32_t>(kRebaseStream);
    dyld->rebaseSize = static_cast<uint32_t>(rebaseStream.size());

    std::vector<uint8_t> bindStream{0x40};
    constexpr char symbol[] = "_objc_msgSendSuper2";
    bindStream.insert(bindStream.end(), symbol, symbol + sizeof(symbol));
    bindStream.push_back(0x70);
    appendULEB(bindStream, kImportPointerOffset);
    bindStream.push_back(0x90);
    bindStream.push_back(0x00);
    std::memcpy(bytes.data() + kBindStream, bindStream.data(), bindStream.size());
    dyld->bindOff = static_cast<uint32_t>(kBindStream);
    dyld->bindSize = static_cast<uint32_t>(bindStream.size());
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
enum class RuntimeFixtureKind {
    Plain,
    Imported,
    Data,
    DynamicLoading,
    ObjCMessage,
    ObjCSuperMessage,
};

std::filesystem::path makeBundle(RuntimeFixtureKind kind) {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-arm64-dbt-runtime-" +
         std::to_string(mosaic::platform::currentProcessId()) + ".app");
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    const auto contents = root / "Contents";
    const auto macos = contents / "MacOS";
    const auto frameworks = contents / "Frameworks";
    std::filesystem::create_directories(macos);
    std::filesystem::create_directories(frameworks);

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
    std::vector<uint8_t> executable;
    switch (kind) {
        case RuntimeFixtureKind::Imported: executable = makeImportedExecutable(); break;
        case RuntimeFixtureKind::Data: executable = makeDataImportedExecutable(); break;
        case RuntimeFixtureKind::DynamicLoading:
            executable = makeDynamicLoadingExecutable();
            break;
        case RuntimeFixtureKind::ObjCMessage: executable = makeObjCMessageExecutable(); break;
        case RuntimeFixtureKind::ObjCSuperMessage:
            executable = makeObjCSuperMessageExecutable();
            break;
        default: executable = makeExecutable(); break;
    }
    writeBinary(macos / "Arm64RuntimeFixture", executable);
    if (kind == RuntimeFixtureKind::DynamicLoading) {
        writeBinary(frameworks / "libDynamicFixture.dylib", makeDynamicFixtureDylib());
    }
    return root;
}

}  // namespace

int main(int argc, char** argv) try {
    const std::string_view mode = argc > 1 ? std::string_view(argv[1]) : std::string_view{};
    const bool importedOnly = mode == "--imported";
    const bool dataOnly = mode == "--data";
    const bool rawHostOnly = mode == "--raw-host";
    const bool dynamicOnly = mode == "--dynamic";
    const bool objcMessageOnly = mode == "--objc-message";
    const bool objcSuperOnly = mode == "--objc-super";
    RuntimeFixtureKind fixtureKind = RuntimeFixtureKind::Plain;
    if (importedOnly || rawHostOnly) fixtureKind = RuntimeFixtureKind::Imported;
    else if (dataOnly) fixtureKind = RuntimeFixtureKind::Data;
    else if (dynamicOnly) fixtureKind = RuntimeFixtureKind::DynamicLoading;
    else if (objcMessageOnly) fixtureKind = RuntimeFixtureKind::ObjCMessage;
    else if (objcSuperOnly) fixtureKind = RuntimeFixtureKind::ObjCSuperMessage;
    std::error_code ignored;
    const auto bundle = makeBundle(fixtureKind);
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
    } else if (dynamicOnly) {
        require(result.fixupCount == 2,
                "dlopen and dlsym are bound through the libSystem provider");
        require(result.exitCode == 42,
                "dlopen fault-in, dlsym normalization and ARM64 export execution succeed");
    } else if (objcMessageOnly) {
        require(result.objectiveCClassCount == 1,
                "libobjc2 registers the guest Objective-C class");
        require(result.objectiveCMethodCount == 1,
                "libobjc2 registers the guest Objective-C method");
        require(result.exitCode == 42,
                "objc_msgSend resolves through libobjc2 and tail-calls the ARM64 IMP");
    } else if (objcSuperOnly) {
        require(result.objectiveCClassCount == 2,
                "libobjc2 registers the Objective-C superclass hierarchy");
        require(result.objectiveCMethodCount == 1,
                "libobjc2 exposes the inherited Objective-C method");
        require(result.exitCode == 42,
                "objc_msgSendSuper2 starts lookup at the superclass ARM64 IMP");
    } else {
        require(result.exitCode == 42,
                "Mach-O LC_MAIN executes through Dynarmic and returns W0=42");
    }
    return 0;
} catch (const std::exception& exception) {
    std::cerr << exception.what() << '\n';
    return 1;
}
