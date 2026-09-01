/*
 * Mosaic — C ABI for the translated carrier runtime.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedRuntimeC.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>
#include <vector>

#include <mosaic/dbt/DarwinX86Runtime.h>
#include <mosaic/dbt/TranslatedAOT.h>
#include <mosaic/dbt/TranslatedBridgeTable.h>
#include <mosaic/dbt/TranslatedExecutionSession.h>

#if defined(__APPLE__)
#include <mach-o/loader.h>
#include <mach/machine.h>
#endif

namespace {

struct CarrierRegions {
    std::span<const uint8_t> code;
    std::span<const uint8_t> metadata;
    std::span<const uint8_t> bridges;
    std::span<uint8_t> guest;
};

void setMessage(mosaic_translated_run_result* result, const char* message) {
    if (result == nullptr) return;
    std::memset(result->message, 0, sizeof(result->message));
    if (message == nullptr) return;
    std::snprintf(result->message, sizeof(result->message), "%s", message);
}

void setStatusMessage(mosaic_translated_run_result* result,
                      const mosaic::core::Status& status) {
    setMessage(result, status.message.empty() ? "translated runtime failed"
                                              : status.message.c_str());
}

#if defined(__APPLE__)
bool machNameEquals(const char raw[16], const char* expected) {
    const size_t length = std::strlen(expected);
    return length <= 16U && std::memcmp(raw, expected, length) == 0 &&
           (length == 16U || raw[length] == '\0');
}

bool addHostOffset(uintptr_t base, uint64_t offset, uintptr_t& out) {
    if (offset > std::numeric_limits<uintptr_t>::max() - base) return false;
    out = base + static_cast<uintptr_t>(offset);
    return true;
}

bool locateCarrierRegions(const void* imageHeader, CarrierRegions& regions) {
    regions = {};
    if (imageHeader == nullptr) return false;
    const auto* header = static_cast<const mach_header_64*>(imageHeader);
    if (header->magic != MH_MAGIC_64 || header->cputype != CPU_TYPE_ARM64 ||
        header->ncmds == 0 || header->ncmds > 4096U ||
        header->sizeofcmds > 1024U * 1024U) {
        return false;
    }

    const auto* rawHeader = reinterpret_cast<const uint8_t*>(header);
    const auto* cursor = rawHeader + sizeof(mach_header_64);
    size_t remaining = header->sizeofcmds;
    uint64_t textVMAddress = 0;
    bool haveTextSegment = false;

    struct LocatedSection {
        uint64_t address = 0;
        uint64_t size = 0;
        bool found = false;
    } code, metadata, bridges, guest;

    for (uint32_t index = 0; index < header->ncmds; ++index) {
        if (remaining < sizeof(load_command)) return false;
        const auto* command = reinterpret_cast<const load_command*>(cursor);
        if (command->cmdsize < sizeof(load_command) || command->cmdsize > remaining) {
            return false;
        }
        if (command->cmd == LC_SEGMENT_64) {
            if (command->cmdsize < sizeof(segment_command_64)) return false;
            const auto* segment = reinterpret_cast<const segment_command_64*>(cursor);
            const uint64_t sectionBytes =
                static_cast<uint64_t>(segment->nsects) * sizeof(section_64);
            if (segment->nsects > 1024U ||
                sectionBytes > command->cmdsize - sizeof(segment_command_64)) {
                return false;
            }
            if (machNameEquals(segment->segname, "__TEXT")) {
                textVMAddress = segment->vmaddr;
                haveTextSegment = true;
            }

            const auto* sections = reinterpret_cast<const section_64*>(
                cursor + sizeof(segment_command_64));
            for (uint32_t sectionIndex = 0; sectionIndex < segment->nsects; ++sectionIndex) {
                const auto& section = sections[sectionIndex];
                LocatedSection* destination = nullptr;
                if (machNameEquals(section.segname, "__TEXT") &&
                    machNameEquals(section.sectname, "__text")) {
                    destination = &code;
                } else if (machNameEquals(section.segname, "__DATA_CONST") &&
                           machNameEquals(section.sectname, "__mosaic_meta")) {
                    destination = &metadata;
                } else if (machNameEquals(section.segname, "__DATA_CONST") &&
                           machNameEquals(section.sectname, "__mosaic_bridges")) {
                    destination = &bridges;
                } else if (machNameEquals(section.segname, "__DATA") &&
                           machNameEquals(section.sectname, "__mosaic_guest")) {
                    destination = &guest;
                }
                if (destination != nullptr) {
                    if (destination->found || section.size == 0) return false;
                    destination->address = section.addr;
                    destination->size = section.size;
                    destination->found = true;
                }
            }
        }
        cursor += command->cmdsize;
        remaining -= command->cmdsize;
    }

    if (remaining != 0 || !haveTextSegment || !code.found || !metadata.found || !guest.found ||
        code.address < textVMAddress || metadata.address < textVMAddress ||
        guest.address < textVMAddress ||
        (bridges.found && bridges.address < textVMAddress) ||
        code.size > std::numeric_limits<size_t>::max() ||
        metadata.size > std::numeric_limits<size_t>::max() ||
        guest.size > std::numeric_limits<size_t>::max() ||
        (bridges.found && bridges.size > std::numeric_limits<size_t>::max())) {
        return false;
    }

    const uintptr_t loadedTextBase = reinterpret_cast<uintptr_t>(imageHeader);
    uintptr_t codeHost = 0;
    uintptr_t metadataHost = 0;
    uintptr_t guestHost = 0;
    uintptr_t bridgesHost = 0;
    if (!addHostOffset(loadedTextBase, code.address - textVMAddress, codeHost) ||
        !addHostOffset(loadedTextBase, metadata.address - textVMAddress, metadataHost) ||
        !addHostOffset(loadedTextBase, guest.address - textVMAddress, guestHost) ||
        (bridges.found && !addHostOffset(loadedTextBase,
                                        bridges.address - textVMAddress,
                                        bridgesHost))) {
        return false;
    }

    regions.code = {reinterpret_cast<const uint8_t*>(codeHost),
                    static_cast<size_t>(code.size)};
    regions.metadata = {reinterpret_cast<const uint8_t*>(metadataHost),
                        static_cast<size_t>(metadata.size)};
    if (bridges.found) {
        regions.bridges = {reinterpret_cast<const uint8_t*>(bridgesHost),
                           static_cast<size_t>(bridges.size)};
    }
    regions.guest = {reinterpret_cast<uint8_t*>(guestHost),
                     static_cast<size_t>(guest.size)};
    return true;
}
#endif

}  // namespace

extern "C" int32_t mosaic_translated_carrier_probe(const void* image_header) {
#if !defined(__APPLE__)
    (void)image_header;
    return 0;
#else
    CarrierRegions regions;
    if (!locateCarrierRegions(image_header, regions) ||
        regions.metadata.size() < sizeof(mosaic::dbt::TranslatedAOTHeader)) {
        return 0;
    }
    mosaic::dbt::TranslatedAOTHeader header;
    std::memcpy(&header, regions.metadata.data(), sizeof(header));
    return header.magic == mosaic::dbt::kTranslatedAOTMagic &&
                   header.version == mosaic::dbt::kTranslatedAOTVersion &&
                   header.hostISA == static_cast<uint8_t>(mosaic::dbt::HostISA::AArch64)
               ? 1
               : 0;
#endif
}

extern "C" int32_t mosaic_translated_carrier_run(
    const void* image_header,
    int32_t argc,
    char* const* argv,
    char* const* envp,
    mosaic_translated_run_result* result) {
    if (result == nullptr) return -1;
    *result = {};
#if !defined(__APPLE__)
    (void)image_header;
    (void)argc;
    (void)argv;
    (void)envp;
    result->stop_reason = MOSAIC_TRANSLATED_RUNTIME_ERROR;
    setMessage(result, "translated carrier runtime requires an Apple host");
    return -1;
#else
    CarrierRegions regions;
    if (!locateCarrierRegions(image_header, regions)) {
        result->stop_reason = MOSAIC_TRANSLATED_RUNTIME_ERROR;
        setMessage(result, "loaded image is not a valid Mosaic translated carrier");
        return -1;
    }

    mosaic::dbt::TranslatedExecutionSession session;
    auto status = session.initialize(regions.metadata, regions.code, regions.guest);
    if (!status) {
        result->stop_reason = MOSAIC_TRANSLATED_RUNTIME_ERROR;
        setStatusMessage(result, status);
        return -1;
    }

    if (!regions.bridges.empty()) {
        mosaic::dbt::TranslatedBridgeTableData bridgeTable;
        status = mosaic::dbt::TranslatedBridgeTable().parse(regions.bridges, bridgeTable);
        if (!status) {
            result->stop_reason = MOSAIC_TRANSLATED_RUNTIME_ERROR;
            setStatusMessage(result, status);
            return -1;
        }
        std::vector<uint64_t> externalTargets;
        externalTargets.reserve(bridgeTable.records.size());
        for (const auto& bridge : bridgeTable.records) {
            externalTargets.push_back(bridge.guestPC);
        }
        status = session.setExternalTargets(externalTargets);
        if (!status) {
            result->stop_reason = MOSAIC_TRANSLATED_RUNTIME_ERROR;
            setStatusMessage(result, status);
            return -1;
        }
    }

    mosaic::dbt::DarwinX86RunResult run;
    status = mosaic::dbt::DarwinX86Runtime().run(
        session, argc, argv, envp, {}, run);
    if (!status) {
        result->stop_reason = MOSAIC_TRANSLATED_RUNTIME_ERROR;
        setStatusMessage(result, status);
        return -1;
    }

    result->exit_code = run.exitCode;
    result->guest_pc = run.guestPC;
    result->runtime_value = run.runtimeValue;
    result->executed_blocks = run.executedBlocks;
    switch (run.reason) {
        case mosaic::dbt::DarwinX86StopReason::Returned:
            result->stop_reason = MOSAIC_TRANSLATED_RETURNED;
            setMessage(result, "translated guest returned from its entry point");
            return 0;
        case mosaic::dbt::DarwinX86StopReason::RuntimeExit:
            result->stop_reason = MOSAIC_TRANSLATED_RUNTIME_EXIT;
            setMessage(result,
                       run.runtimeExitKind == mosaic::dbt::RuntimeExitKind::ExternalTarget
                           ? "translated guest reached a precompiled external import bridge"
                           : "translated guest reached an unhandled ABI transition");
            return 0;
        case mosaic::dbt::DarwinX86StopReason::AOTCoverageFailure:
            result->stop_reason = MOSAIC_TRANSLATED_AOT_COVERAGE_FAILURE;
            setMessage(result, "translated guest reached a PC not present in the precompiled AOT map");
            return 0;
        case mosaic::dbt::DarwinX86StopReason::StepLimit:
            result->stop_reason = MOSAIC_TRANSLATED_STEP_LIMIT;
            setMessage(result, "translated guest exceeded the block execution limit");
            return 0;
    }

    result->stop_reason = MOSAIC_TRANSLATED_RUNTIME_ERROR;
    setMessage(result, "translated runtime returned an unknown stop reason");
    return -1;
#endif
}

extern "C" int32_t mosaic_translated_carrier_run_flat(
    const void* image_header,
    int32_t argc,
    char* const* argv,
    char* const* envp,
    int32_t* stop_reason,
    int32_t* exit_code,
    uint64_t* guest_pc,
    uint64_t* runtime_value,
    uint64_t* executed_blocks,
    char* message,
    size_t message_capacity) {
    if (stop_reason == nullptr || exit_code == nullptr || guest_pc == nullptr ||
        runtime_value == nullptr || executed_blocks == nullptr || message == nullptr ||
        message_capacity == 0) {
        return -1;
    }

    mosaic_translated_run_result result{};
    const int32_t status = mosaic_translated_carrier_run(
        image_header, argc, argv, envp, &result);
    *stop_reason = result.stop_reason;
    *exit_code = result.exit_code;
    *guest_pc = result.guest_pc;
    *runtime_value = result.runtime_value;
    *executed_blocks = result.executed_blocks;
    std::snprintf(message, message_capacity, "%s", result.message);
    return status;
}
