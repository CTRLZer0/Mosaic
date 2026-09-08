#include <mosaic/runtime/DarwinMainABI.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace {
struct Fixture {
    std::vector<uint8_t> bytes;
    mach_header_64* header;
    segment_command_64* segment;
    entry_point_command* main;

    Fixture() : bytes(4096, 0) {
        header = reinterpret_cast<mach_header_64*>(bytes.data());
        header->magic = MH_MAGIC_64;
        header->cputype = CPU_TYPE_ARM64;
        header->filetype = MH_EXECUTE;
        header->ncmds = 2;
        header->sizeofcmds = sizeof(segment_command_64) + sizeof(entry_point_command);

        segment = reinterpret_cast<segment_command_64*>(bytes.data() + sizeof(mach_header_64));
        segment->cmd = LC_SEGMENT_64;
        segment->cmdsize = sizeof(segment_command_64);
        std::memcpy(segment->segname, "__TEXT", 6);
        segment->vmaddr = 0x100000000ULL;
        segment->vmsize = 0x1000;
        segment->fileoff = 0;
        segment->filesize = 0x1000;
        segment->maxprot = VM_PROT_READ | VM_PROT_EXECUTE;
        segment->initprot = VM_PROT_READ | VM_PROT_EXECUTE;

        main = reinterpret_cast<entry_point_command*>(
            reinterpret_cast<uint8_t*>(segment) + sizeof(segment_command_64));
        main->cmd = LC_MAIN;
        main->cmdsize = sizeof(entry_point_command);
        main->entryoff = 0x400;
        main->stacksize = 0x800000;
    }
};

int fourArgumentMain(int argc, char**, char**, char** apple) {
    return argc == 7 && apple != nullptr && apple[0] != nullptr ? 73 : -1;
}
}

int main() {
    static_assert(sizeof(MosaicDarwinMainFunc) == sizeof(void*));
    MosaicDarwinMainFunc abiProbe = fourArgumentMain;
    char executable[] = "executable_path=/guest/tool";
    char* apple[] = {executable, nullptr};
    assert(abiProbe(7, nullptr, nullptr, apple) == 73);

    Fixture valid;
    MosaicDarwinEntryInfo info{};
    auto status = mosaicDarwinResolveLCMain(valid.header, 0x2000, &info);
    assert(status == MOSAIC_DARWIN_ENTRY_OK);
    assert(info.entryOffset == 0x400);
    assert(info.preferredAddress == 0x100000400ULL);
    assert(info.requestedStackSize == 0x800000ULL);
    assert(reinterpret_cast<uintptr_t>(info.runtimeAddress) == 0x100002400ULL);

    Fixture nonZeroFileOffset;
    nonZeroFileOffset.segment->fileoff = 0x200;
    nonZeroFileOffset.segment->vmaddr = 0x500000000ULL;
    nonZeroFileOffset.main->entryoff = 0x280;
    status = mosaicDarwinResolveLCMain(nonZeroFileOffset.header, 0, &info);
    assert(status == MOSAIC_DARWIN_ENTRY_OK);
    assert(info.preferredAddress == 0x500000280ULL);

    Fixture nonExecutable;
    nonExecutable.segment->initprot = VM_PROT_READ;
    assert(mosaicDarwinResolveLCMain(nonExecutable.header, 0, nullptr) ==
           MOSAIC_DARWIN_ENTRY_NOT_EXECUTABLE);

    Fixture headerEntry;
    headerEntry.main->entryoff = sizeof(mach_header_64);
    assert(mosaicDarwinResolveLCMain(headerEntry.header, 0, nullptr) ==
           MOSAIC_DARWIN_ENTRY_IN_HEADER);

    Fixture malformed;
    malformed.segment->cmdsize = 0;
    assert(mosaicDarwinResolveLCMain(malformed.header, 0, nullptr) ==
           MOSAIC_DARWIN_ENTRY_BAD_COMMAND);

    Fixture missing;
    missing.main->cmd = LC_UUID;
    assert(mosaicDarwinResolveLCMain(missing.header, 0, nullptr) ==
           MOSAIC_DARWIN_ENTRY_NO_LC_MAIN);

    std::cout << "darwin LC_MAIN ABI contracts passed\n";
    return 0;
}
