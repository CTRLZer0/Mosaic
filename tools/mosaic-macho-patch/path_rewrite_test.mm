/*
 * Mosaic — converted guest loader-path contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Verifies that converting an app MH_EXECUTE into a dlopen-able dylib keeps
 * embedded-framework resolution anchored to the staged guest bundle rather
 * than to the Mosaic runner executable.
 */
#import <Foundation/Foundation.h>
#import <mach-o/loader.h>
#import <mach/machine.h>
#import <mach/vm_prot.h>

#import "MosaicMachO.h"

#include <cassert>
#include <cstring>

namespace {

uint32_t align8(uint32_t value) {
    return (value + 7u) & ~7u;
}

template <typename Command>
uint32_t commandSizeForString(NSString* string) {
    return align8((uint32_t)sizeof(Command) + (uint32_t)strlen(string.UTF8String) + 1u);
}

void appendRPath(NSMutableData* commands, NSString* path) {
    const uint32_t size = commandSizeForString<rpath_command>(path);
    const NSUInteger start = commands.length;
    [commands increaseLengthBy:size];
    auto* command = reinterpret_cast<rpath_command*>(
        static_cast<uint8_t*>(commands.mutableBytes) + start);
    std::memset(command, 0, size);
    command->cmd = LC_RPATH;
    command->cmdsize = size;
    command->path.offset = sizeof(rpath_command);
    std::memcpy(reinterpret_cast<uint8_t*>(command) + command->path.offset,
                path.UTF8String, strlen(path.UTF8String) + 1u);
}

void appendDependency(NSMutableData* commands, NSString* path) {
    const uint32_t size = commandSizeForString<dylib_command>(path);
    const NSUInteger start = commands.length;
    [commands increaseLengthBy:size];
    auto* command = reinterpret_cast<dylib_command*>(
        static_cast<uint8_t*>(commands.mutableBytes) + start);
    std::memset(command, 0, size);
    command->cmd = LC_LOAD_DYLIB;
    command->cmdsize = size;
    command->dylib.name.offset = sizeof(dylib_command);
    std::memcpy(reinterpret_cast<uint8_t*>(command) + command->dylib.name.offset,
                path.UTF8String, strlen(path.UTF8String) + 1u);
}

NSData* syntheticExecutable(void) {
    NSMutableData* commands = [NSMutableData data];

    const uint32_t segmentSize = sizeof(segment_command_64) + sizeof(section_64);
    [commands increaseLengthBy:segmentSize];
    auto* segment = reinterpret_cast<segment_command_64*>(commands.mutableBytes);
    std::memset(segment, 0, segmentSize);
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = segmentSize;
    std::memcpy(segment->segname, "__TEXT", sizeof("__TEXT"));
    segment->vmaddr = 0x100000000ull;
    segment->vmsize = 0x4000;
    segment->fileoff = 0;
    segment->filesize = 0x1000;
    segment->maxprot = VM_PROT_READ | VM_PROT_EXECUTE;
    segment->initprot = VM_PROT_READ | VM_PROT_EXECUTE;
    segment->nsects = 1;
    auto* section = reinterpret_cast<section_64*>(
        reinterpret_cast<uint8_t*>(segment) + sizeof(segment_command_64));
    std::memcpy(section->sectname, "__text", sizeof("__text"));
    std::memcpy(section->segname, "__TEXT", sizeof("__TEXT"));

    appendRPath(commands, @"@executable_path/Frameworks");
    appendDependency(commands, @"@executable_path/Frameworks/Test.framework/Test");

    const uint32_t headerAndCommands =
        (uint32_t)sizeof(mach_header_64) + (uint32_t)commands.length;
    const uint32_t textOffset = align8(headerAndCommands + 128u);
    // NSMutableData may reallocate while commands are appended, so reacquire
    // the segment/section pointers before writing offsets derived afterwards.
    segment = reinterpret_cast<segment_command_64*>(commands.mutableBytes);
    section = reinterpret_cast<section_64*>(
        reinterpret_cast<uint8_t*>(segment) + sizeof(segment_command_64));
    section->offset = textOffset;
    section->addr = 0x100000000ull + textOffset;
    section->size = 16;

    NSMutableData* image = [NSMutableData dataWithLength:textOffset + 16u];
    auto* header = reinterpret_cast<mach_header_64*>(image.mutableBytes);
    std::memset(header, 0, sizeof(*header));
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->cpusubtype = CPU_SUBTYPE_ARM64_ALL;
    header->filetype = MH_EXECUTE;
    header->ncmds = 3;
    header->sizeofcmds = (uint32_t)commands.length;
    header->flags = MH_PIE;
    std::memcpy(static_cast<uint8_t*>(image.mutableBytes) + sizeof(*header),
                commands.bytes, commands.length);
    return image;
}

NSString* commandString(const load_command* command, uint32_t offset) {
    assert(offset < command->cmdsize);
    const char* value = reinterpret_cast<const char*>(command) + offset;
    assert(std::memchr(value, '\0', command->cmdsize - offset) != nullptr);
    return [NSString stringWithUTF8String:value];
}

}  // namespace

int main(void) {
    @autoreleasepool {
        NSError* error = nil;
        NSData* patched = MOSAICPatchGuestMachO(
            syntheticExecutable(), @"guest.dylib", &error);
        assert(patched != nil);
        assert(error == nil);

        const auto* header = reinterpret_cast<const mach_header_64*>(patched.bytes);
        assert(header->filetype == MH_DYLIB);

        BOOL sawRPath = NO;
        BOOL sawDependency = NO;
        const uint8_t* cursor = static_cast<const uint8_t*>(patched.bytes) + sizeof(*header);
        const uint8_t* end = cursor + header->sizeofcmds;
        for (uint32_t index = 0; index < header->ncmds; ++index) {
            assert(cursor + sizeof(load_command) <= end);
            const auto* command = reinterpret_cast<const load_command*>(cursor);
            assert(command->cmdsize >= sizeof(load_command));
            assert(cursor + command->cmdsize <= end);
            if (command->cmd == LC_RPATH) {
                const auto* rpath = reinterpret_cast<const rpath_command*>(command);
                assert([commandString(command, rpath->path.offset)
                    isEqualToString:@"@loader_path/Frameworks"]);
                sawRPath = YES;
            } else if (command->cmd == LC_LOAD_DYLIB) {
                const auto* dylib = reinterpret_cast<const dylib_command*>(command);
                assert([commandString(command, dylib->dylib.name.offset)
                    isEqualToString:@"@loader_path/Frameworks/Test.framework/Test"]);
                sawDependency = YES;
            }
            cursor += command->cmdsize;
        }
        assert(sawRPath);
        assert(sawDependency);
    }
    return 0;
}
