/*
 * Mosaic — Android native symbol namespace contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Synthetic GNU/SysV hash, dependency-scope and platform ABI isolation
 *         resolver coverage.
 * Changelog:
 * - 2026-09-01: require libnativewindow to reject libandroid asset symbols.
 * - 2026-09-01: initial native symbol namespace contracts.
 */
#include <mosaic/android/AndroidNativeSymbols.h>

#include <cassert>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr uint64_t kBase = 0x10000;
constexpr size_t kDynamicOffset = 0x200;
constexpr size_t kSymbolOffset = 0x300;
constexpr size_t kStringOffset = 0x400;
constexpr size_t kHashOffset = 0x500;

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

uint32_t gnuHash(std::string_view name) {
    uint32_t hash = 5381;
    for (const unsigned char c : name) hash = hash * 33u + c;
    return hash;
}

struct SyntheticImage {
    std::vector<uint8_t> bytes;
    mosaic::android::AndroidElfInfo elf;
};

SyntheticImage makeImage(std::string_view exportedName, bool useGnuHash) {
    SyntheticImage image;
    image.bytes.resize(0x1000, 0);

    // Enough ELF64/program-header structure for bounded PT_DYNAMIC discovery.
    image.bytes[0] = 0x7f;
    image.bytes[1] = 'E';
    image.bytes[2] = 'L';
    image.bytes[3] = 'F';
    write64(image.bytes, 32, 64);
    write16(image.bytes, 54, 56);
    write16(image.bytes, 56, 2);

    // PT_LOAD covers the whole synthetic file.
    write32(image.bytes, 64, 1);
    write32(image.bytes, 68, 0x6);
    write64(image.bytes, 72, 0);
    write64(image.bytes, 80, kBase);
    write64(image.bytes, 96, image.bytes.size());
    write64(image.bytes, 104, image.bytes.size());
    write64(image.bytes, 112, 0x1000);

    // PT_DYNAMIC points at two entries: one hash table and DT_NULL.
    constexpr size_t dynamicPh = 64 + 56;
    write32(image.bytes, dynamicPh, 2);
    write64(image.bytes, dynamicPh + 8, kDynamicOffset);
    write64(image.bytes, dynamicPh + 16, kBase + kDynamicOffset);
    write64(image.bytes, dynamicPh + 32, 32);
    write64(image.bytes, dynamicPh + 40, 32);
    write64(image.bytes, dynamicPh + 48, 8);

    write64(image.bytes, kDynamicOffset, useGnuHash ? 0x6ffffef5u : 4u);
    write64(image.bytes, kDynamicOffset + 8, kBase + kHashOffset);
    write64(image.bytes, kDynamicOffset + 16, 0);
    write64(image.bytes, kDynamicOffset + 24, 0);

    image.bytes[kStringOffset] = 0;
    for (size_t index = 0; index < exportedName.size(); ++index) {
        image.bytes[kStringOffset + 1 + index] = static_cast<uint8_t>(exportedName[index]);
    }
    image.bytes[kStringOffset + 1 + exportedName.size()] = 0;

    const size_t symbol = kSymbolOffset + 24;
    write32(image.bytes, symbol, 1);
    image.bytes[symbol + 4] = static_cast<uint8_t>((1u << 4u) | 2u);  // GLOBAL FUNC
    image.bytes[symbol + 5] = 0;
    write16(image.bytes, symbol + 6, 1);
    write64(image.bytes, symbol + 8, kBase + 0x700);
    write64(image.bytes, symbol + 16, 8);

    if (useGnuHash) {
        const uint32_t hash = gnuHash(exportedName);
        write32(image.bytes, kHashOffset, 1);       // nbuckets
        write32(image.bytes, kHashOffset + 4, 1);   // symoffset
        write32(image.bytes, kHashOffset + 8, 1);   // bloom_size
        write32(image.bytes, kHashOffset + 12, 5);  // bloom_shift
        const uint64_t bloom = (uint64_t{1} << (hash % 64u)) |
            (uint64_t{1} << ((hash >> 5u) % 64u));
        write64(image.bytes, kHashOffset + 16, bloom);
        write32(image.bytes, kHashOffset + 24, 1);          // bucket
        write32(image.bytes, kHashOffset + 28, hash | 1u);  // terminal chain
    } else {
        write32(image.bytes, kHashOffset, 1);      // nbucket
        write32(image.bytes, kHashOffset + 4, 2);  // nchain
        write32(image.bytes, kHashOffset + 8, 1);  // bucket[0]
        write32(image.bytes, kHashOffset + 12, 0); // chain[0]
        write32(image.bytes, kHashOffset + 16, 0); // chain[1]
    }

    image.elf.loadSegments.push_back(mosaic::android::AndroidElfLoadSegment{
        0, image.bytes.size(), kBase, image.bytes.size(), 0x1000, 0x6,
    });
    image.elf.hasDynamicTable = true;
    image.elf.dynamic.hasSymbolTable = true;
    image.elf.dynamic.symbolTableVirtualAddress = kBase + kSymbolOffset;
    image.elf.dynamic.symbolEntrySize = 24;
    image.elf.dynamic.hasStringTable = true;
    image.elf.dynamic.stringTableVirtualAddress = kBase + kStringOffset;
    image.elf.dynamic.stringTableSize = 128;
    return image;
}

class FakePlatformResolver final
    : public mosaic::android::AndroidNativePlatformSymbolResolver {
public:
    void* resolve(std::string_view soname,
                  std::string_view symbol) const noexcept override {
        if (soname == "libandroid.so" && symbol == "platform_symbol") {
            return const_cast<int*>(&token_);
        }
        return nullptr;
    }

private:
    int token_ = 7;
};

}  // namespace

int main() {
    using namespace mosaic::android;

    auto sysv = makeImage("sysv_symbol", false);
    AndroidElfDynamicSymbol symbol;
    assert(lookupAndroidElfExport(sysv.bytes, sysv.elf, "sysv_symbol", symbol));
    assert(symbol.name == "sysv_symbol");
    assert(symbol.value == kBase + 0x700);
    const auto missingSysv = lookupAndroidElfExport(sysv.bytes, sysv.elf, "missing", symbol);
    assert(!missingSysv);
    assert(missingSysv.code == mosaic::core::StatusCode::NotFound);

    auto gnu = makeImage("gnu_symbol", true);
    assert(lookupAndroidElfExport(gnu.bytes, gnu.elf, "gnu_symbol", symbol));
    assert(symbol.name == "gnu_symbol");
    const auto missingGnu = lookupAndroidElfExport(gnu.bytes, gnu.elf, "missing", symbol);
    assert(!missingGnu);
    assert(missingGnu.code == mosaic::core::StatusCode::NotFound);

    auto unrelated = makeImage("unrelated_symbol", false);
    AndroidNativeLinkPlan plan;
    plan.abi = ApkAbi::Arm64V8a;
    plan.libraries.resize(3);
    plan.libraries[0].soname = "libconsumer.so";
    plan.libraries[0].elf = sysv.elf;
    plan.libraries[0].dependencies.push_back(AndroidNativeDependency{
        "libprovider.so", AndroidNativeDependencyKind::Packaged, 1,
    });
    plan.libraries[0].dependencies.push_back(AndroidNativeDependency{
        "libandroid.so", AndroidNativeDependencyKind::Platform,
    });
    plan.libraries[1].soname = "libprovider.so";
    plan.libraries[1].elf = gnu.elf;
    plan.libraries[2].soname = "libunrelated.so";
    plan.libraries[2].elf = unrelated.elf;

    AndroidNativeLookupScope scope;
    assert(buildAndroidNativeLookupScope(plan, 0, scope));
    assert(scope.packagedLibraryIndices == std::vector<size_t>({0, 1}));
    assert(scope.platformLibraries == std::vector<std::string>({"libandroid.so"}));

    const std::vector<AndroidNativeLibraryImageView> images = {
        {0, sysv.bytes, 0x10000000},
        {1, gnu.bytes, 0x20000000},
        {2, unrelated.bytes, 0x30000000},
    };
    FakePlatformResolver platform;
    AndroidNativeResolvedSymbol resolved;
    assert(resolveAndroidNativeSymbol(plan, images, 0, "gnu_symbol", &platform, resolved));
    assert(resolved.found);
    assert(resolved.origin == AndroidNativeSymbolOrigin::Packaged);
    assert(resolved.planLibraryIndex == 1);
    assert(resolved.library == "libprovider.so");
    assert(resolved.address == 0x20000000 + kBase + 0x700);

    const auto unrelatedStatus = resolveAndroidNativeSymbol(
        plan, images, 0, "unrelated_symbol", &platform, resolved);
    assert(!unrelatedStatus);
    assert(unrelatedStatus.code == mosaic::core::StatusCode::NotFound);

    assert(resolveAndroidNativeSymbol(
        plan, images, 0, "platform_symbol", &platform, resolved));
    assert(resolved.origin == AndroidNativeSymbolOrigin::Platform);
    assert(resolved.library == "libandroid.so");
    assert(resolved.address != 0);

    MosaicAndroidPlatformSymbolResolver mosaicPlatform;
    assert(mosaicPlatform.resolve("libandroid.so", "AAssetManager_open") != nullptr);
    assert(mosaicPlatform.resolve("libnativewindow.so", "ANativeWindow_getWidth") != nullptr);
    assert(mosaicPlatform.resolve("libnativewindow.so", "AAssetManager_open") == nullptr);

    // Unresolved DT_NEEDED dependencies fail the scope before symbol lookup.
    plan.libraries[0].dependencies.push_back(AndroidNativeDependency{
        "libmissing.so", AndroidNativeDependencyKind::Unresolved,
    });
    const auto unresolvedScope = buildAndroidNativeLookupScope(plan, 0, scope);
    assert(!unresolvedScope);
    assert(unresolvedScope.code == mosaic::core::StatusCode::NotFound);
    return 0;
}
