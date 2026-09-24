/*
 * Mosaic — Android native relocation application contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Synthetic RELATIVE, platform-symbol, undefined-weak relocation and
 *         whole-namespace symbol-audit tests.
 * Changelog:
 * - 2026-09-18: cover the missing-platform-symbol audit.
 * - 2026-09-01: initial relocation application coverage.
 */
#include <mosaic/android/AndroidNativeRelocator.h>

#include <cassert>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace {

constexpr uint64_t kBase = 0x10000;
constexpr size_t kDynamicOffset = 0x200;
constexpr size_t kSymbolOffset = 0x300;
constexpr size_t kStringOffset = 0x400;
constexpr size_t kHashOffset = 0x500;
constexpr size_t kRelaOffset = 0x600;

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

class FakePlatformResolver final
    : public mosaic::android::AndroidNativePlatformSymbolResolver {
public:
    void* resolve(std::string_view soname,
                  std::string_view symbol) const noexcept override {
        if (soname == "libandroid.so" && symbol == "external_fn") {
            return const_cast<int*>(&token_);
        }
        return nullptr;
    }

    [[nodiscard]] uint64_t address() const noexcept {
        return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(const_cast<int*>(&token_)));
    }

private:
    int token_ = 42;
};

}  // namespace

int main() {
    using namespace mosaic::android;

    std::vector<uint8_t> source(0x1000, 0);
    source[0] = 0x7f;
    source[1] = 'E';
    source[2] = 'L';
    source[3] = 'F';
    write64(source, 32, 64);
    write16(source, 54, 56);
    write16(source, 56, 2);

    write32(source, 64, 1);
    write32(source, 68, 0x6);
    write64(source, 72, 0);
    write64(source, 80, kBase);
    write64(source, 96, source.size());
    write64(source, 104, source.size());
    write64(source, 112, 0x1000);

    constexpr size_t dynamicPh = 64 + 56;
    write32(source, dynamicPh, 2);
    write64(source, dynamicPh + 8, kDynamicOffset);
    write64(source, dynamicPh + 16, kBase + kDynamicOffset);
    write64(source, dynamicPh + 32, 32);
    write64(source, dynamicPh + 40, 32);
    write64(source, dynamicPh + 48, 8);
    write64(source, kDynamicOffset, 4);  // DT_HASH
    write64(source, kDynamicOffset + 8, kBase + kHashOffset);

    // Empty SysV export buckets are still a valid bounded lookup structure.
    write32(source, kHashOffset, 1);      // nbucket
    write32(source, kHashOffset + 4, 3);  // nchain
    write32(source, kHashOffset + 8, 0);  // bucket[0]
    write32(source, kHashOffset + 12, 0);
    write32(source, kHashOffset + 16, 0);
    write32(source, kHashOffset + 20, 0);

    const std::string_view external = "external_fn";
    const std::string_view weak = "missing_weak";
    source[kStringOffset] = 0;
    size_t cursor = kStringOffset + 1;
    const uint32_t externalOffset = static_cast<uint32_t>(cursor - kStringOffset);
    for (const char c : external) source[cursor++] = static_cast<uint8_t>(c);
    source[cursor++] = 0;
    const uint32_t weakOffset = static_cast<uint32_t>(cursor - kStringOffset);
    for (const char c : weak) source[cursor++] = static_cast<uint8_t>(c);
    source[cursor] = 0;

    const size_t externalSymbol = kSymbolOffset + 24;
    write32(source, externalSymbol, externalOffset);
    source[externalSymbol + 4] = static_cast<uint8_t>((1u << 4u) | 2u);  // GLOBAL FUNC
    write16(source, externalSymbol + 6, 0);  // SHN_UNDEF

    const size_t weakSymbol = kSymbolOffset + 48;
    write32(source, weakSymbol, weakOffset);
    source[weakSymbol + 4] = static_cast<uint8_t>((2u << 4u) | 2u);  // WEAK FUNC
    write16(source, weakSymbol + 6, 0);

    AndroidElfInfo elf;
    elf.hasDynamicTable = true;
    elf.loadSegments.push_back(AndroidElfLoadSegment{
        0, source.size(), kBase, source.size(), 0x1000, 0x6,
    });
    elf.dynamic.hasSymbolTable = true;
    elf.dynamic.symbolTableVirtualAddress = kBase + kSymbolOffset;
    elf.dynamic.symbolEntrySize = 24;
    elf.dynamic.hasStringTable = true;
    elf.dynamic.stringTableVirtualAddress = kBase + kStringOffset;
    elf.dynamic.stringTableSize = 128;

    // Two GLOB_DAT references for the symbol audit below: one to the undefined
    // global that needs a provider, one to the undefined weak that must stay exempt.
    // A TLS descriptor relocation follows so the relocation-type audit has an entry
    // the direct application tier cannot apply.
    write64(source, kRelaOffset, kBase + 0x30);
    write64(source, kRelaOffset + 8, (1ull << 32u) | kAArch64RelocationGlobDat);
    write64(source, kRelaOffset + 16, 0);
    write64(source, kRelaOffset + 24, kBase + 0x38);
    write64(source, kRelaOffset + 32, (2ull << 32u) | kAArch64RelocationGlobDat);
    write64(source, kRelaOffset + 40, 0);
    write64(source, kRelaOffset + 48, kBase + 0x40);
    write64(source, kRelaOffset + 56, kAArch64RelocationTlsDesc);
    write64(source, kRelaOffset + 64, 0);
    elf.dynamic.relocationTables.push_back(AndroidElfRelocationTable{
        AndroidElfRelocationFormat::Rela, kBase + kRelaOffset, 72, 24, false,
    });

    AndroidNativeLinkPlan plan;
    plan.abi = ApkAbi::Arm64V8a;
    plan.libraries.resize(1);
    plan.libraries[0].soname = "libconsumer.so";
    plan.libraries[0].elf = elf;
    plan.libraries[0].dependencies.push_back(AndroidNativeDependency{
        "libandroid.so", AndroidNativeDependencyKind::Platform,
    });

    const std::vector<AndroidNativeLibraryImageView> symbolImages = {
        {0, source, 0x10000000},
    };
    std::vector<uint8_t> mapped(0x100, 0);
    AndroidNativeWritableImageView target;
    target.planLibraryIndex = 0;
    target.memory = mapped;
    target.imageVirtualStart = kBase;
    target.loadBias = 0x10000000;

    AndroidNativeRelocationSet relocations;
    relocations.relocations.push_back(AndroidNativeRelocation{
        kBase + 0x10, kAArch64RelocationRelative, 0, 0x20, true, false,
    });
    relocations.relocations.push_back(AndroidNativeRelocation{
        kBase + 0x18, kAArch64RelocationGlobDat, 1, 0, true, false,
    });
    relocations.relocations.push_back(AndroidNativeRelocation{
        kBase + 0x20, kAArch64RelocationAbs64, 2, 0, true, false,
    });
    relocations.relocations.push_back(AndroidNativeRelocation{
        kBase + 0x28, kAArch64RelocationNone, 0, 0, false, false,
    });

    FakePlatformResolver platform;
    AndroidNativeRelocationReport report;
    assert(applyAndroidNativeRelocations(plan, symbolImages, target,
                                         relocations, &platform, report));
    assert(report.applied == 3);
    assert(report.skippedNone == 1);
    assert(report.weakUnresolved == 1);
    assert(read64(mapped, 0x10) == 0x10000020);
    assert(read64(mapped, 0x18) == platform.address());
    assert(read64(mapped, 0x20) == 0);

    AndroidNativeRelocationSet unsupported = relocations;
    unsupported.unsupportedTypes.push_back(kAArch64RelocationTlsDesc);
    const auto unsupportedStatus = applyAndroidNativeRelocations(
        plan, symbolImages, target, unsupported, &platform, report);
    assert(!unsupportedStatus);
    assert(unsupportedStatus.code == mosaic::core::StatusCode::Unsupported);

    // The audit names every entry point no provider satisfies, so one load failure
    // describes the whole platform surface an install needs. Undefined weak
    // references stay exempt exactly as ELF requires.
    std::vector<AndroidNativeUnresolvedSymbol> unresolved;
    assert(auditAndroidNativeSymbolRequirements(plan, symbolImages, nullptr, unresolved));
    assert(unresolved.size() == 1);
    assert(unresolved[0].name == "external_fn");
    assert(unresolved[0].consumers.size() == 1);
    assert(unresolved[0].consumers[0] == "libconsumer.so");

    assert(auditAndroidNativeSymbolRequirements(plan, symbolImages, &platform, unresolved));
    assert(unresolved.empty());

    // Relocation classes outside the direct tier are reported separately, because
    // they gate execution even once every symbol has a provider.
    std::vector<uint32_t> unsupportedTypes;
    assert(auditAndroidNativeRelocationTypes(plan, symbolImages, unsupportedTypes));
    assert(unsupportedTypes.size() == 1);
    assert(unsupportedTypes[0] == kAArch64RelocationTlsDesc);
    return 0;
}
