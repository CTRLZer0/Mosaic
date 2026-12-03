#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef MH_MAGIC_64
#define MH_MAGIC_64 0xfeedfacf
#endif
#ifndef MH_EXECUTE
#define MH_EXECUTE 0x2
#endif
#ifndef MH_DYLIB
#define MH_DYLIB 0x6
#endif
#ifndef CPU_TYPE_ARM64
#define CPU_TYPE_ARM64 0x0100000c
#endif
#ifndef CPU_TYPE_X86_64
#define CPU_TYPE_X86_64 0x01000007
#endif
#ifndef LC_SEGMENT_64
#define LC_SEGMENT_64 0x19
#endif
#ifndef LC_SYMTAB
#define LC_SYMTAB 0x2
#endif
#ifndef LC_UNIXTHREAD
#define LC_UNIXTHREAD 0x5
#endif
#ifndef LC_LOAD_DYLIB
#define LC_LOAD_DYLIB 0xc
#endif
#ifndef LC_ID_DYLIB
#define LC_ID_DYLIB 0xd
#endif
#ifndef LC_CODE_SIGNATURE
#define LC_CODE_SIGNATURE 0x1d
#endif
#ifndef LC_MAIN
#define LC_MAIN 0x80000028
#endif
#ifndef LC_BUILD_VERSION
#define LC_BUILD_VERSION 0x32
#endif
#ifndef SEG_TEXT
#define SEG_TEXT "__TEXT"
#endif
#ifndef SEG_LINKEDIT
#define SEG_LINKEDIT "__LINKEDIT"
#endif

struct mach_header_64 {
    uint32_t magic;
    int32_t cputype;
    int32_t cpusubtype;
    uint32_t filetype;
    uint32_t ncmds;
    uint32_t sizeofcmds;
    uint32_t flags;
    uint32_t reserved;
};

struct load_command {
    uint32_t cmd;
    uint32_t cmdsize;
};

struct segment_command_64 {
    uint32_t cmd;
    uint32_t cmdsize;
    char segname[16];
    uint64_t vmaddr;
    uint64_t vmsize;
    uint64_t fileoff;
    uint64_t filesize;
    int32_t maxprot;
    int32_t initprot;
    uint32_t nsects;
    uint32_t flags;
};

struct section_64 {
    char sectname[16];
    char segname[16];
    uint64_t addr;
    uint64_t size;
    uint32_t offset;
    uint32_t align;
    uint32_t reloff;
    uint32_t nreloc;
    uint32_t flags;
    uint32_t reserved1;
    uint32_t reserved2;
    uint32_t reserved3;
};

struct entry_point_command {
    uint32_t cmd;
    uint32_t cmdsize;
    uint64_t entryoff;
    uint64_t stacksize;
};

union lc_str {
    uint32_t offset;
};

struct dylib {
    union lc_str name;
    uint32_t timestamp;
    uint32_t current_version;
    uint32_t compatibility_version;
};

struct dylib_command {
    uint32_t cmd;
    uint32_t cmdsize;
    struct dylib dylib;
};

struct linkedit_data_command {
    uint32_t cmd;
    uint32_t cmdsize;
    uint32_t dataoff;
    uint32_t datasize;
};

struct build_version_command {
    uint32_t cmd;
    uint32_t cmdsize;
    uint32_t platform;
    uint32_t minos;
    uint32_t sdk;
    uint32_t ntools;
};

#ifdef __cplusplus
}
#endif
