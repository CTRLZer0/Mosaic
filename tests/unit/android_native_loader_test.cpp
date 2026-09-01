/*
 * Mosaic — Android native namespace loader contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: End-to-end synthetic ELF materialization and RELATIVE relocation
 *         coverage for the experimental Android native namespace loader.
 * Changelog:
 * - 2026-09-01: initial ELF -> materialize -> relocate contract.
 */
#include <mosaic/android/AndroidNativeLoader.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

constexpr uint64_t kBase = 0x10000;
constexpr size_t kFileSize = 0x800;
constexpr uint64_t kMemorySize = 0x1000;
constexpr size_t kDynamicOffset = 0x180;
constexpr size_t kRelaOffset = 0x300;
constexpr uint64_t kRelocationTarget = kBase + 0x900;

void write16(std::vector<uint8_t>& bytes, size_t offset, uint16_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
}

void write32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1] = static_cast<uint8_t>(value >> 8u);
    bytes[offset + 2] = static_cast<uint8_t>(value >> 16u);
    bytes[offset + 3] = static_cast<uint8_t>(value >> 24u);
}

void write64(std::vector<uint8_t>& bytes, size_t offset, uint64_t value) {
    write32(bytes, offset, static_cast<uint32_t>(value));
    write32(bytes, offset + 4, static_cast<uint32_t>(value >> 32u));
}

uint64_t read64(const std::vector<uint8_t>& bytes, size_t offset) {
    uint64_t value = 0;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

void writeDynamic(std::vector<uint8_t>& bytes,
                  size_t& offset,
                  int64_t tag,
                  uint64_t value) {
    write64(bytes, offset, static_cast<uint64_t>(tag));
    write64(bytes, offset + 8, value);
    offset += 16;
}

std::vector<uint8_t> makeRelocatableElf() {
    std::vector<uint8_t> bytes(kFileSize, 0);

    // ELF64 little-endian AArch64 ET_DYN.
    bytes[0] = 0x7f;
    bytes[1] = 'E';
    bytes[2] = 'L';
    bytes[3] = 'F';
    bytes[4] = 2;
    bytes[5] = 1;
    bytes[6] = 1;
    write16(bytes, 16, 3);
    write16(bytes, 18, 183);
    write32(bytes, 20, 1);
    write64(bytes, 32, 64);
    write16(bytes, 52, 64);
    write16(bytes, 54, 56);
    write16(bytes, 56, 2);

    // One R/W PT_LOAD with a file-backed prefix and zero-filled BSS tail.
    size_t ph = 64;
    write32(bytes, ph, 1);
    write32(bytes, ph + 4, 0x6);
    write64(bytes, ph + 8, 0);
    write64(bytes, ph + 16, kBase);
    write64(bytes, ph + 24, kBase);
    write64(bytes, ph + 32, kFileSize);
    write64(bytes, ph + 40, kMemorySize);
    write64(bytes, ph + 48, 0x1000);

    // PT_DYNAMIC resides inside the file-backed load range.
    ph += 56;
    write32(bytes, ph, 2);
    write32(bytes, ph + 4, 0x6);
    write64(bytes, ph + 8, kDynamicOffset);
    write64(bytes, ph + 16, kBase + kDynamicOffset);
    write64(bytes, ph + 24, kBase + kDynamicOffset);

    size_t dyn = kDynamicOffset;
    writeDynamic(bytes, dyn, 7, kBase + kRelaOffset);  // DT_RELA
    writeDynamic(bytes, dyn, 8, 24);                   // DT_RELASZ
    writeDynamic(bytes, dyn, 9, 24);                   // DT_RELAENT
    writeDynamic(bytes, dyn, 0, 0);                    // DT_NULL
    const uint64_t dynamicSize = dyn - kDynamicOffset;
    write64(bytes, 64 + 56 + 32, dynamicSize);
    write64(bytes, 64 + 56 + 40, dynamicSize);

    // R_AARCH64_RELATIVE at a BSS address: *(B + 0x900) = B + 0x40.
    write64(bytes, kRelaOffset, kRelocationTarget);
    write64(bytes, kRelaOffset + 8,
            mosaic::android::kAArch64RelocationRelative);
    write64(bytes, kRelaOffset + 16, 0x40);

    // A recognizable file-backed byte proves that materialization copied data.
    bytes[0x700] = 0x5a;
    return bytes;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    const auto source = makeRelocatableElf();
    AndroidElfInfo inspected;
    assert(inspectAndroidElf(source, inspected));
    assert(inspected.hasDynamicTable);
    assert(inspected.loadSegments.size() == 1);
    assert(inspected.loadSegments[0].fileSize == kFileSize);
    assert(inspected.loadSegments[0].memorySize == kMemorySize);
    assert(inspected.dynamic.relocationTables.size() == 1);

    AndroidNativeLinkPlan plan;
    plan.abi = ApkAbi::Arm64V8a;
    AndroidNativeLibraryPlan library;
    library.path = "lib/arm64-v8a/libloader_contract.so";
    library.fileName = "libloader_contract.so";
    library.soname = library.fileName;
    library.aliases.push_back(library.fileName);
    library.elf = inspected;
    plan.libraries.push_back(std::move(library));
    plan.loadGroups.push_back(AndroidNativeLoadGroup{{0}, false});
    assert(plan.readyToLoad());

    const std::vector<AndroidNativeLibrarySourceView> sources = {
        {0, source},
    };
    AndroidNativeLoadedNamespace loaded;
    assert(linkAndroidNativeImages(plan, sources, 4096, nullptr, loaded));
    assert(loaded.libraries.size() == 1);
    assert(!loaded.requiresCopyMapping);
    assert(!loaded.requiresPagePermissionEmulation);

    const auto& linked = loaded.libraries[0];
    assert(linked.relocated);
    assert(linked.layout.imageStart == kBase);
    assert(linked.layout.imageSize == kMemorySize);
    assert(linked.imageBytes.size() == kMemorySize);
    assert(linked.sourceBytes == source);
    assert(linked.imageBytes[0x700] == 0x5a);

    // The BSS tail was initially zero and then only the relocation target was
    // modified by the relocation pass.
    assert(linked.imageBytes[0x850] == 0);
    assert(linked.relocationReport.applied == 1);
    assert(linked.relocationReport.skippedNone == 0);
    assert(linked.relocationReport.weakUnresolved == 0);
    assert(read64(linked.imageBytes, 0x900) == linked.loadBias + 0x40);

    const auto views = loaded.symbolViews();
    assert(views.size() == 1);
    assert(views[0].planLibraryIndex == 0);
    assert(views[0].loadBias == linked.loadBias);
    assert(views[0].bytes.size() == source.size());

    // Missing/duplicated source identity must fail before any partial namespace
    // can be exposed to later JNI/native execution.
    AndroidNativeLoadedNamespace rejected;
    const std::vector<AndroidNativeLibrarySourceView> missing;
    const auto missingStatus = linkAndroidNativeImages(plan, missing, 4096, nullptr, rejected);
    assert(!missingStatus);
    assert(missingStatus.code == mosaic::core::StatusCode::InvalidArgument);

    const std::vector<AndroidNativeLibrarySourceView> duplicated = {
        {0, source},
        {0, source},
    };
    const auto duplicateStatus = linkAndroidNativeImages(
        plan, duplicated, 4096, nullptr, rejected);
    assert(!duplicateStatus);
    assert(duplicateStatus.code == mosaic::core::StatusCode::InvalidArgument ||
           duplicateStatus.code == mosaic::core::StatusCode::IntegrityFailure);
    return 0;
}
