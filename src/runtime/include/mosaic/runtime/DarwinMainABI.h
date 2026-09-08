/*
 * Mosaic — Darwin LC_MAIN ABI and in-memory entry-point validation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#ifndef MOSAIC_RUNTIME_DARWIN_MAIN_ABI_H
#define MOSAIC_RUNTIME_DARWIN_MAIN_ABI_H

#include <mach-o/loader.h>
#include <mach/vm_prot.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*MosaicDarwinMainFunc)(int, char**, char**, char**);

typedef enum MosaicDarwinEntryStatus {
    MOSAIC_DARWIN_ENTRY_OK = 0,
    MOSAIC_DARWIN_ENTRY_NULL_HEADER,
    MOSAIC_DARWIN_ENTRY_BAD_MAGIC,
    MOSAIC_DARWIN_ENTRY_BAD_COMMAND_TABLE,
    MOSAIC_DARWIN_ENTRY_BAD_COMMAND,
    MOSAIC_DARWIN_ENTRY_NO_LC_MAIN,
    MOSAIC_DARWIN_ENTRY_DUPLICATE_LC_MAIN,
    MOSAIC_DARWIN_ENTRY_CONFLICTING_UNIXTHREAD,
    MOSAIC_DARWIN_ENTRY_NO_TEXT_SEGMENT,
    MOSAIC_DARWIN_ENTRY_IN_HEADER,
    MOSAIC_DARWIN_ENTRY_NOT_FILE_BACKED,
    MOSAIC_DARWIN_ENTRY_NOT_EXECUTABLE,
    MOSAIC_DARWIN_ENTRY_ADDRESS_OVERFLOW
} MosaicDarwinEntryStatus;

typedef struct MosaicDarwinEntryInfo {
    void* runtimeAddress;
    uint64_t entryOffset;
    uint64_t preferredAddress;
    uint64_t segmentVMAddress;
    uint64_t segmentFileOffset;
    uint64_t segmentFileSize;
    uint64_t requestedStackSize;
} MosaicDarwinEntryInfo;

static inline const char* mosaicDarwinEntryStatusName(MosaicDarwinEntryStatus status) {
    switch (status) {
        case MOSAIC_DARWIN_ENTRY_OK: return "ok";
        case MOSAIC_DARWIN_ENTRY_NULL_HEADER: return "null-header";
        case MOSAIC_DARWIN_ENTRY_BAD_MAGIC: return "bad-magic";
        case MOSAIC_DARWIN_ENTRY_BAD_COMMAND_TABLE: return "bad-command-table";
        case MOSAIC_DARWIN_ENTRY_BAD_COMMAND: return "bad-command";
        case MOSAIC_DARWIN_ENTRY_NO_LC_MAIN: return "no-lc-main";
        case MOSAIC_DARWIN_ENTRY_DUPLICATE_LC_MAIN: return "duplicate-lc-main";
        case MOSAIC_DARWIN_ENTRY_CONFLICTING_UNIXTHREAD: return "conflicting-unixthread";
        case MOSAIC_DARWIN_ENTRY_NO_TEXT_SEGMENT: return "no-text-segment";
        case MOSAIC_DARWIN_ENTRY_IN_HEADER: return "entry-in-header";
        case MOSAIC_DARWIN_ENTRY_NOT_FILE_BACKED: return "entry-not-file-backed";
        case MOSAIC_DARWIN_ENTRY_NOT_EXECUTABLE: return "entry-not-executable";
        case MOSAIC_DARWIN_ENTRY_ADDRESS_OVERFLOW: return "address-overflow";
    }
    return "unknown";
}

static inline MosaicDarwinEntryStatus mosaicDarwinResolveLCMain(
    const struct mach_header_64* header, intptr_t slide, MosaicDarwinEntryInfo* output) {
    if (output != NULL) *output = (MosaicDarwinEntryInfo){0};
    if (header == NULL) return MOSAIC_DARWIN_ENTRY_NULL_HEADER;
    if (header->magic != MH_MAGIC_64) return MOSAIC_DARWIN_ENTRY_BAD_MAGIC;
    if (header->ncmds == 0 || header->ncmds > 65535U ||
        header->sizeofcmds < header->ncmds * sizeof(struct load_command) ||
        header->sizeofcmds > (64U << 20)) {
        return MOSAIC_DARWIN_ENTRY_BAD_COMMAND_TABLE;
    }

    const uint8_t* cursor = (const uint8_t*)header + sizeof(*header);
    size_t remaining = header->sizeofcmds;
    uint64_t entryOffset = 0;
    uint64_t requestedStackSize = 0;
    uint64_t preferredLoadAddress = 0;
    unsigned mainCount = 0;
    unsigned threadCount = 0;
    unsigned textCount = 0;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        if (remaining < sizeof(struct load_command)) return MOSAIC_DARWIN_ENTRY_BAD_COMMAND;
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmdsize < sizeof(struct load_command) || command->cmdsize > remaining)
            return MOSAIC_DARWIN_ENTRY_BAD_COMMAND;
        if (command->cmd == LC_MAIN) {
            if (command->cmdsize < sizeof(struct entry_point_command))
                return MOSAIC_DARWIN_ENTRY_BAD_COMMAND;
            ++mainCount;
            const struct entry_point_command* entry =
                (const struct entry_point_command*)command;
            entryOffset = entry->entryoff;
            requestedStackSize = entry->stacksize;
        } else if (command->cmd == LC_UNIXTHREAD) {
            ++threadCount;
        }
        if (command->cmd == LC_SEGMENT_64 &&
            command->cmdsize >= sizeof(struct segment_command_64)) {
            const struct segment_command_64* segment =
                (const struct segment_command_64*)command;
            if (strncmp(segment->segname, SEG_TEXT, sizeof(segment->segname)) == 0) {
                ++textCount;
                preferredLoadAddress = segment->vmaddr;
            }
        }
        cursor += command->cmdsize;
        remaining -= command->cmdsize;
    }
    if (mainCount == 0) return MOSAIC_DARWIN_ENTRY_NO_LC_MAIN;
    if (mainCount != 1) return MOSAIC_DARWIN_ENTRY_DUPLICATE_LC_MAIN;
    if (threadCount != 0) return MOSAIC_DARWIN_ENTRY_CONFLICTING_UNIXTHREAD;
    if (textCount != 1) return MOSAIC_DARWIN_ENTRY_NO_TEXT_SEGMENT;
    if (entryOffset < sizeof(*header) + header->sizeofcmds)
        return MOSAIC_DARWIN_ENTRY_IN_HEADER;

    if (preferredLoadAddress > UINT64_MAX - entryOffset)
        return MOSAIC_DARWIN_ENTRY_ADDRESS_OVERFLOW;
    const uint64_t preferred = preferredLoadAddress + entryOffset;

    cursor = (const uint8_t*)header + sizeof(*header);
    remaining = header->sizeofcmds;
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        const struct load_command* command = (const struct load_command*)cursor;
        if (command->cmd == LC_SEGMENT_64 && command->cmdsize >= sizeof(struct segment_command_64)) {
            const struct segment_command_64* segment = (const struct segment_command_64*)command;
            if (preferred >= segment->vmaddr) {
                const uint64_t delta = preferred - segment->vmaddr;
                if (delta < segment->vmsize) {
                    if ((segment->initprot & VM_PROT_EXECUTE) == 0)
                        return MOSAIC_DARWIN_ENTRY_NOT_EXECUTABLE;
                    if (delta >= segment->filesize)
                        return MOSAIC_DARWIN_ENTRY_NOT_FILE_BACKED;
                    if (preferred > (uint64_t)UINTPTR_MAX)
                        return MOSAIC_DARWIN_ENTRY_ADDRESS_OVERFLOW;
                    uintptr_t runtime = (uintptr_t)preferred;
                    if (slide >= 0) {
                        const uintptr_t positiveSlide = (uintptr_t)slide;
                        if (runtime > UINTPTR_MAX - positiveSlide)
                            return MOSAIC_DARWIN_ENTRY_ADDRESS_OVERFLOW;
                        runtime += positiveSlide;
                    } else {
                        const uintptr_t negativeSlide = (uintptr_t)(-(slide + 1)) + 1U;
                        if (runtime < negativeSlide)
                            return MOSAIC_DARWIN_ENTRY_ADDRESS_OVERFLOW;
                        runtime -= negativeSlide;
                    }
                    if (output != NULL) {
                        output->runtimeAddress = (void*)runtime;
                        output->entryOffset = entryOffset;
                        output->preferredAddress = preferred;
                        output->segmentVMAddress = segment->vmaddr;
                        output->segmentFileOffset = segment->fileoff;
                        output->segmentFileSize = segment->filesize;
                        output->requestedStackSize = requestedStackSize;
                    }
                    return MOSAIC_DARWIN_ENTRY_OK;
                }
            }
        }
        cursor += command->cmdsize;
        remaining -= command->cmdsize;
    }
    (void)remaining;
    return MOSAIC_DARWIN_ENTRY_NOT_FILE_BACKED;
}

#ifdef __cplusplus
}
#endif
#endif /* MOSAIC_RUNTIME_DARWIN_MAIN_ABI_H */
