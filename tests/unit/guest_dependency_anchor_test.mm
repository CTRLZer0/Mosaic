#import "MosaicMachO.h"
#import <mach-o/loader.h>
#include <cassert>
#include <cstring>

static NSData* fixture(uint32_t kind, NSString* path) {
    uint32_t offset = kind == LC_RPATH ? sizeof(rpath_command) : sizeof(dylib_command);
    uint32_t size = (offset + (uint32_t)strlen(path.UTF8String) + 1 + 7) & ~7u;
    NSMutableData* data = [NSMutableData dataWithLength:sizeof(mach_header_64) + size];
    auto* header = (mach_header_64*)data.mutableBytes;
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->filetype = MH_DYLIB;
    header->ncmds = 1;
    header->sizeofcmds = size;
    auto* command = (load_command*)(header + 1);
    command->cmd = kind;
    command->cmdsize = size;
    // Both commands place their string offset immediately after load_command.
    *(uint32_t*)(command + 1) = offset;
    memcpy((char*)command + offset, path.UTF8String, strlen(path.UTF8String) + 1);
    return data;
}


static NSData* compactCurlFixtureWithSlack(void) {
    constexpr uint32_t payloadOffset = 4096;
    const char* path = "@rpath/libcurl.4.dylib";
    const uint32_t dylibSize = 48;
    const uint32_t segmentSize = sizeof(segment_command_64) + sizeof(section_64);
    NSMutableData* data = [NSMutableData dataWithLength:payloadOffset + 64];
    auto* header = (mach_header_64*)data.mutableBytes;
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->filetype = MH_DYLIB;
    header->ncmds = 2;
    header->sizeofcmds = dylibSize + segmentSize;

    auto* dylib = (dylib_command*)(header + 1);
    dylib->cmd = LC_LOAD_DYLIB;
    dylib->cmdsize = dylibSize;
    dylib->dylib.name.offset = sizeof(dylib_command);
    memcpy((char*)dylib + dylib->dylib.name.offset, path, strlen(path) + 1);

    auto* segment = (segment_command_64*)((uint8_t*)dylib + dylibSize);
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = segmentSize;
    memcpy(segment->segname, "__TEXT", 6);
    segment->filesize = data.length;
    segment->nsects = 1;
    auto* section = (section_64*)((uint8_t*)segment + sizeof(segment_command_64));
    memcpy(section->sectname, "__text", 6);
    memcpy(section->segname, "__TEXT", 6);
    section->offset = payloadOffset;
    return data;
}

static NSString* pathOf(NSData* data) {
    const auto* command = (const load_command*)((const mach_header_64*)data.bytes + 1);
    uint32_t offset = *(const uint32_t*)(command + 1);
    return [NSString stringWithUTF8String:(const char*)command + offset];
}

int main() {
    @autoreleasepool {
        const uint32_t kinds[] = {LC_LOAD_DYLIB, LC_LOAD_WEAK_DYLIB, LC_REEXPORT_DYLIB,
                                 LC_LOAD_UPWARD_DYLIB, LC_LAZY_LOAD_DYLIB, LC_RPATH};
        for (uint32_t kind : kinds) {
            NSData* source = fixture(kind, @"@executable_path/../Frameworks/libmath.0.dylib");
            NSError* error = nil;
            NSData* patched = MOSAICPatchGuestDylibAtPath(source,
                @"Contents/Frameworks/libconsumer.dylib", @"Contents/MacOS/guest", &error);
            if (patched == nil) NSLog(@"patch command %u failed: %@", kind, error);
            assert(patched != nil && error == nil);
            assert([pathOf(patched) isEqualToString:@"@loader_path/libmath.0.dylib"]);
            assert([pathOf(source) hasPrefix:@"@executable_path/"]);
            assert(patched.length == source.length);
        }
        NSData* nested = MOSAICPatchGuestDylibAtPath(
            fixture(LC_LOAD_DYLIB, @"@executable_path/../Frameworks/libmath.0.dylib"),
            @"Contents/Frameworks/Kit.framework/Versions/A/Kit", @"Contents/MacOS/guest", nil);
        assert([pathOf(nested) isEqualToString:@"@loader_path/../../../libmath.0.dylib"]);
        NSData* rpath = MOSAICPatchGuestDylibAtPath(
            fixture(LC_RPATH, @"@executable_path/../Frameworks"),
            @"Contents/Frameworks/libconsumer.dylib", @"Contents/MacOS/guest", nil);
        assert([pathOf(rpath) isEqualToString:@"@loader_path"]);
        NSData* identity = MOSAICPatchGuestDylibAtPath(
            fixture(LC_ID_DYLIB, @"@executable_path/libconsumer.dylib"),
            @"Contents/Frameworks/libconsumer.dylib", @"Contents/MacOS/guest", nil);
        assert([pathOf(identity) isEqualToString:@"@executable_path/libconsumer.dylib"]);
        NSError* error = nil;
        NSData* overflow = MOSAICPatchGuestDylibAtPath(fixture(LC_RPATH, @"@executable_path"),
            @"a/b/c/d/e/f/g/h/i/j/k/libconsumer.dylib", @"Contents/MacOS/guest", &error);
        assert(overflow == nil && error != nil);

        NSData* compact = compactCurlFixtureWithSlack();
        const auto* compactHeader = (const mach_header_64*)compact.bytes;
        const uint32_t oldCommandsSize = compactHeader->sizeofcmds;
        NSError* growthError = nil;
        NSData* grown = MOSAICPatchGuestDylibAtPath(compact,
            @"Contents/Resources/lib/hdf5/plugin/lib__nch5shuffle.dylib",
            @"Contents/MacOS/FreeCAD", &growthError);
        assert(grown != nil && growthError == nil);
        assert([pathOf(grown) isEqualToString:@"@rpath/MCu.framework/MCu"]);
        assert(grown.length == compact.length);
        const auto* grownHeader = (const mach_header_64*)grown.bytes;
        assert(grownHeader->sizeofcmds > oldCommandsSize);
        const auto* first = (const load_command*)(grownHeader + 1);
        const auto* second = (const segment_command_64*)((const uint8_t*)first + first->cmdsize);
        assert(second->cmd == LC_SEGMENT_64 && second->nsects == 1);
        const auto* text = (const section_64*)((const uint8_t*)second + sizeof(segment_command_64));
        assert(text->offset == 4096);
    }
}
