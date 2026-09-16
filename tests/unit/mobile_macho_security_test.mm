#import <Foundation/Foundation.h>
#import <mach-o/loader.h>
#import <sys/mman.h>
#import <unistd.h>

#import "MosaicMachO.h"

static void Require(BOOL condition, NSString* message) {
    if (condition) return;
    fprintf(stderr, "%s\n", message.UTF8String ?: "Mach-O security contract failed");
    abort();
}

static void FillHeader(struct mach_header_64* header, uint32_t ncmds, uint32_t sizeofcmds) {
    memset(header, 0, sizeof(*header));
    header->magic = MH_MAGIC_64;
    header->cputype = CPU_TYPE_ARM64;
    header->cpusubtype = CPU_SUBTYPE_ARM64_ALL;
    header->filetype = MH_EXECUTE;
    header->ncmds = ncmds;
    header->sizeofcmds = sizeofcmds;
}

static NSData* MalformedSingleCommand(uint32_t command, uint32_t commandSize) {
    NSMutableData* data = [NSMutableData dataWithLength:
        sizeof(struct mach_header_64) + sizeof(struct load_command)];
    FillHeader((struct mach_header_64*)data.mutableBytes, 1, sizeof(struct load_command));
    struct load_command* load = (struct load_command*)((uint8_t*)data.mutableBytes +
        sizeof(struct mach_header_64));
    load->cmd = command;
    load->cmdsize = commandSize;
    return data;
}

static void TestGuardedTruncatedSegment(void) {
    const size_t page = (size_t)getpagesize();
    uint8_t* mapping = (uint8_t*)mmap(NULL, page * 2, PROT_READ | PROT_WRITE,
                                     MAP_PRIVATE | MAP_ANON, -1, 0);
    Require(mapping != MAP_FAILED, @"cannot create Mach-O guard mapping");
    Require(mprotect(mapping + page, page, PROT_NONE) == 0, @"cannot protect Mach-O guard page");
    const size_t length = sizeof(struct mach_header_64) + sizeof(struct load_command);
    uint8_t* bytes = mapping + page - length;
    memset(bytes, 0, length);
    FillHeader((struct mach_header_64*)bytes, 1, sizeof(struct load_command));
    struct load_command* load = (struct load_command*)(bytes + sizeof(struct mach_header_64));
    load->cmd = LC_SEGMENT_64;
    load->cmdsize = sizeof(struct load_command);
    NSData* data = [NSData dataWithBytesNoCopy:bytes length:length freeWhenDone:NO];
    NSError* error = nil;
    Require(MOSAICParseMachO(data, &error) == nil, @"truncated LC_SEGMENT_64 must be rejected");
    Require(munmap(mapping, page * 2) == 0, @"cannot release Mach-O guard mapping");
}

static void TestCommandCountMismatch(void) {
    NSMutableData* data = [NSMutableData dataWithLength:
        sizeof(struct mach_header_64) + sizeof(struct load_command)];
    FillHeader((struct mach_header_64*)data.mutableBytes, 2, sizeof(struct load_command));
    struct load_command* load = (struct load_command*)((uint8_t*)data.mutableBytes +
        sizeof(struct mach_header_64));
    load->cmd = LC_UUID;
    load->cmdsize = sizeof(struct load_command);
    NSError* error = nil;
    Require(MOSAICParseMachO(data, &error) == nil, @"ncmds/sizeofcmds mismatch must be rejected");
}

static void TestMisalignedCommandChain(void) {
    const size_t commandsSize = 9u + sizeof(struct load_command);
    NSMutableData* data = [NSMutableData dataWithLength:
        sizeof(struct mach_header_64) + commandsSize];
    FillHeader((struct mach_header_64*)data.mutableBytes, 2, (uint32_t)commandsSize);
    uint8_t* commands = (uint8_t*)data.mutableBytes + sizeof(struct mach_header_64);
    struct load_command first = {LC_UUID, 9};
    struct load_command second = {LC_MAIN, sizeof(struct load_command)};
    memcpy(commands, &first, sizeof(first));
    memcpy(commands + 9u, &second, sizeof(second));
    NSError* error = nil;
    Require(MOSAICParseMachO(data, &error) == nil,
            @"misaligned Mach-O load-command chains must be rejected before dereference");
}

static void TestCodeSignatureBounds(void) {
    NSMutableData* data = [NSMutableData dataWithLength:
        sizeof(struct mach_header_64) + sizeof(struct linkedit_data_command)];
    FillHeader((struct mach_header_64*)data.mutableBytes, 1, sizeof(struct linkedit_data_command));
    struct linkedit_data_command* command = (struct linkedit_data_command*)((uint8_t*)data.mutableBytes +
        sizeof(struct mach_header_64));
    command->cmd = LC_CODE_SIGNATURE;
    command->cmdsize = sizeof(*command);
    command->dataoff = (uint32_t)data.length - 1;
    command->datasize = 64;
    NSError* error = nil;
    Require(MOSAICParseMachO(data, &error) == nil, @"out-of-bounds LC_CODE_SIGNATURE must be rejected");
}

static void TestSegmentSectionBounds(void) {
    NSMutableData* data = [NSMutableData dataWithLength:
        sizeof(struct mach_header_64) + sizeof(struct segment_command_64)];
    FillHeader((struct mach_header_64*)data.mutableBytes, 1, sizeof(struct segment_command_64));
    struct segment_command_64* segment = (struct segment_command_64*)((uint8_t*)data.mutableBytes +
        sizeof(struct mach_header_64));
    segment->cmd = LC_SEGMENT_64;
    segment->cmdsize = sizeof(*segment);
    segment->nsects = 1;
    NSError* error = nil;
    Require(MOSAICParseMachO(data, &error) == nil, @"truncated LC_SEGMENT_64 section table must be rejected");
}
static void TestBuildVersionBounds(void) {
    NSMutableData* data = [NSMutableData dataWithLength:
        sizeof(struct mach_header_64) + sizeof(struct build_version_command)];
    FillHeader((struct mach_header_64*)data.mutableBytes, 1, sizeof(struct build_version_command));
    struct build_version_command* build = (struct build_version_command*)((uint8_t*)data.mutableBytes +
        sizeof(struct mach_header_64));
    build->cmd = LC_BUILD_VERSION;
    build->cmdsize = sizeof(*build);
    build->ntools = 1;
    NSError* error = nil;
    Require(MOSAICParseMachO(data, &error) == nil, @"truncated LC_BUILD_VERSION tool list must be rejected");
}

int main(void) {
    @autoreleasepool {
        TestGuardedTruncatedSegment();
        TestCommandCountMismatch();
        TestMisalignedCommandChain();
        TestCodeSignatureBounds();
        TestSegmentSectionBounds();
        TestBuildVersionBounds();
        NSError* error = nil;
        NSData* shortSegment = MalformedSingleCommand(LC_SEGMENT_64, sizeof(struct load_command));
        Require(MOSAICPatchGuestMachO(shortSegment, @"guest", &error) == nil,
                @"patcher must fail closed on a truncated load command");
        fprintf(stderr, "mobile Mach-O security contracts passed\n");
        return 0;
    }
}
