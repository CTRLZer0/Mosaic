/*
 * Mosaic — experimental Android native symbol namespace.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Implements bounded GNU/SysV ELF hash lookup and Android dependency
 *         scopes without falling through to the host process symbol namespace.
 * Changelog:
 * - 2026-09-01: isolate libnativewindow.so exports from libandroid asset symbols.
 * - 2026-09-01: initial packaged/platform native symbol resolver.
 */
#include <mosaic/android/AndroidNativeSymbols.h>

#include <mosaic/android/AndroidLibAndroidABI.h>
#include <mosaic/android/AndroidNativeGraphicsABI.h>

#include <algorithm>
#include <limits>
#include <optional>
#include <queue>
#include <utility>

namespace mosaic::android {
namespace {

constexpr size_t kElf64HeaderSize = 64;
constexpr size_t kElf64ProgramHeaderSize = 56;
constexpr size_t kElf64DynamicEntrySize = 16;
constexpr uint32_t kProgramDynamic = 2;
constexpr int64_t kDynamicNull = 0;
constexpr int64_t kDynamicHash = 4;
constexpr int64_t kDynamicGnuHash = 0x6ffffef5;
constexpr uint32_t kMaxHashBuckets = 1u << 20u;
constexpr uint32_t kMaxHashSymbols = 1u << 20u;
constexpr uint32_t kMaxGnuBloomWords = 1u << 20u;

uint16_t read16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) |
           (static_cast<uint16_t>(p[1]) << 8u);
}

uint32_t read32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

uint64_t read64(const uint8_t* p) {
    return static_cast<uint64_t>(read32(p)) |
           (static_cast<uint64_t>(read32(p + 4)) << 32u);
}

int64_t readSigned64(const uint8_t* p) {
    return static_cast<int64_t>(read64(p));
}

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

bool multiplyWouldOverflow(uint64_t lhs, uint64_t rhs) {
    return lhs != 0 && rhs > std::numeric_limits<uint64_t>::max() / lhs;
}

bool rangeWithin(uint64_t offset, uint64_t length, size_t total) {
    return offset <= total && length <= static_cast<uint64_t>(total) - offset;
}

std::optional<uint64_t> virtualToFileOffset(const AndroidElfInfo& elf,
                                            uint64_t virtualAddress,
                                            uint64_t length,
                                            size_t fileSize) {
    for (const auto& load : elf.loadSegments) {
        if (virtualAddress < load.virtualAddress) continue;
        const uint64_t delta = virtualAddress - load.virtualAddress;
        if (delta > load.fileSize || length > load.fileSize - delta ||
            addWouldOverflow(load.fileOffset, delta)) {
            continue;
        }
        const uint64_t fileOffset = load.fileOffset + delta;
        if (rangeWithin(fileOffset, length, fileSize)) return fileOffset;
    }
    return std::nullopt;
}

core::Status read32AtVirtual(std::span<const uint8_t> bytes,
                             const AndroidElfInfo& elf,
                             uint64_t virtualAddress,
                             uint32_t& out) {
    const auto fileOffset = virtualToFileOffset(elf, virtualAddress, sizeof(uint32_t), bytes.size());
    if (!fileOffset.has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF hash metadata is outside file-backed PT_LOAD data");
    }
    out = read32(bytes.data() + *fileOffset);
    return core::Status::ok();
}

core::Status read64AtVirtual(std::span<const uint8_t> bytes,
                             const AndroidElfInfo& elf,
                             uint64_t virtualAddress,
                             uint64_t& out) {
    const auto fileOffset = virtualToFileOffset(elf, virtualAddress, sizeof(uint64_t), bytes.size());
    if (!fileOffset.has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF GNU hash bloom filter exceeds file-backed data");
    }
    out = read64(bytes.data() + *fileOffset);
    return core::Status::ok();
}

core::Status findDynamicHashTables(std::span<const uint8_t> bytes,
                                   std::optional<uint64_t>& sysvHash,
                                   std::optional<uint64_t>& gnuHash) {
    sysvHash.reset();
    gnuHash.reset();
    if (bytes.size() < kElf64HeaderSize) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF is too small for dynamic hash discovery");
    }

    const uint64_t phoff = read64(bytes.data() + 32);
    const uint16_t phentsize = read16(bytes.data() + 54);
    const uint16_t phnum = read16(bytes.data() + 56);
    if (phentsize != kElf64ProgramHeaderSize || phnum == 0 || phnum > 4096 ||
        multiplyWouldOverflow(phnum, kElf64ProgramHeaderSize)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF program headers are invalid during hash discovery");
    }
    const uint64_t tableSize = static_cast<uint64_t>(phnum) * kElf64ProgramHeaderSize;
    if (!rangeWithin(phoff, tableSize, bytes.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF program headers exceed file bounds during hash discovery");
    }

    std::optional<uint64_t> dynamicOffset;
    std::optional<uint64_t> dynamicSize;
    for (uint16_t index = 0; index < phnum; ++index) {
        const uint8_t* ph = bytes.data() + phoff +
            static_cast<uint64_t>(index) * kElf64ProgramHeaderSize;
        if (read32(ph) != kProgramDynamic) continue;
        if (dynamicOffset.has_value()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android ELF contains multiple PT_DYNAMIC segments");
        }
        dynamicOffset = read64(ph + 8);
        dynamicSize = read64(ph + 32);
    }
    if (!dynamicOffset.has_value() || !dynamicSize.has_value() || *dynamicSize == 0 ||
        *dynamicSize % kElf64DynamicEntrySize != 0 ||
        !rangeWithin(*dynamicOffset, *dynamicSize, bytes.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF PT_DYNAMIC is unavailable for hash discovery");
    }

    bool terminated = false;
    const uint64_t count = *dynamicSize / kElf64DynamicEntrySize;
    for (uint64_t index = 0; index < count; ++index) {
        const uint8_t* entry = bytes.data() + *dynamicOffset + index * kElf64DynamicEntrySize;
        const int64_t tag = readSigned64(entry);
        const uint64_t value = read64(entry + 8);
        if (tag == kDynamicNull) {
            terminated = true;
            break;
        }
        if (tag == kDynamicHash) {
            if (sysvHash.has_value() && *sysvHash != value) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android ELF contains conflicting DT_HASH entries");
            }
            sysvHash = value;
        } else if (tag == kDynamicGnuHash) {
            if (gnuHash.has_value() && *gnuHash != value) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android ELF contains conflicting DT_GNU_HASH entries");
            }
            gnuHash = value;
        }
    }
    if (!terminated) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android ELF PT_DYNAMIC is not DT_NULL terminated");
    }
    if (!sysvHash.has_value() && !gnuHash.has_value()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android ELF exposes neither DT_GNU_HASH nor DT_HASH");
    }
    return core::Status::ok();
}

uint32_t sysvHash(std::string_view name) {
    uint32_t hash = 0;
    for (const unsigned char c : name) {
        hash = (hash << 4u) + c;
        const uint32_t high = hash & 0xf0000000u;
        if (high != 0) hash ^= high >> 24u;
        hash &= ~high;
    }
    return hash;
}

uint32_t gnuHash(std::string_view name) {
    uint32_t hash = 5381;
    for (const unsigned char c : name) hash = hash * 33u + c;
    return hash;
}

bool isExportedDefinition(const AndroidElfDynamicSymbol& symbol) {
    constexpr uint8_t kBindingGlobal = 1;
    constexpr uint8_t kBindingWeak = 2;
    constexpr uint8_t kVisibilityDefault = 0;
    constexpr uint8_t kVisibilityProtected = 3;
    const uint8_t visibility = symbol.visibility & 0x3u;
    return !symbol.undefined() &&
           (symbol.binding == kBindingGlobal || symbol.binding == kBindingWeak) &&
           (visibility == kVisibilityDefault || visibility == kVisibilityProtected);
}

core::Status lookupSysvHash(std::span<const uint8_t> bytes,
                            const AndroidElfInfo& elf,
                            uint64_t hashAddress,
                            std::string_view name,
                            AndroidElfDynamicSymbol& out) {
    uint32_t bucketCount = 0;
    uint32_t chainCount = 0;
    auto status = read32AtVirtual(bytes, elf, hashAddress, bucketCount);
    if (!status) return status;
    if (addWouldOverflow(hashAddress, 4)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android DT_HASH header overflows address space");
    }
    status = read32AtVirtual(bytes, elf, hashAddress + 4, chainCount);
    if (!status) return status;
    if (bucketCount == 0 || chainCount == 0 || bucketCount > kMaxHashBuckets ||
        chainCount > kMaxHashSymbols) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android DT_HASH dimensions are invalid or excessive");
    }

    const uint64_t bucketsAddress = hashAddress + 8;
    if (multiplyWouldOverflow(bucketCount, sizeof(uint32_t)) ||
        addWouldOverflow(bucketsAddress, static_cast<uint64_t>(bucketCount) * sizeof(uint32_t))) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android DT_HASH bucket table overflows address space");
    }
    const uint64_t chainsAddress = bucketsAddress +
        static_cast<uint64_t>(bucketCount) * sizeof(uint32_t);

    uint32_t symbolIndex = 0;
    const uint64_t bucketOffset = static_cast<uint64_t>(sysvHash(name) % bucketCount) * 4u;
    status = read32AtVirtual(bytes, elf, bucketsAddress + bucketOffset, symbolIndex);
    if (!status) return status;

    uint32_t traversed = 0;
    while (symbolIndex != 0) {
        if (symbolIndex >= chainCount || ++traversed > chainCount) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android DT_HASH chain is cyclic or out of range");
        }
        AndroidElfDynamicSymbol candidate;
        status = readAndroidElfDynamicSymbol(bytes, elf, symbolIndex, candidate);
        if (!status) return status;
        if (candidate.name == name && isExportedDefinition(candidate)) {
            out = std::move(candidate);
            return core::Status::ok();
        }
        status = read32AtVirtual(bytes, elf,
                                 chainsAddress + static_cast<uint64_t>(symbolIndex) * 4u,
                                 symbolIndex);
        if (!status) return status;
    }
    return core::Status::error(core::StatusCode::NotFound,
                               "Android ELF symbol not present in DT_HASH");
}

core::Status lookupGnuHash(std::span<const uint8_t> bytes,
                           const AndroidElfInfo& elf,
                           uint64_t hashAddress,
                           std::string_view name,
                           AndroidElfDynamicSymbol& out) {
    uint32_t bucketCount = 0;
    uint32_t symbolOffset = 0;
    uint32_t bloomSize = 0;
    uint32_t bloomShift = 0;
    auto status = read32AtVirtual(bytes, elf, hashAddress, bucketCount);
    if (!status) return status;
    status = read32AtVirtual(bytes, elf, hashAddress + 4, symbolOffset);
    if (!status) return status;
    status = read32AtVirtual(bytes, elf, hashAddress + 8, bloomSize);
    if (!status) return status;
    status = read32AtVirtual(bytes, elf, hashAddress + 12, bloomShift);
    if (!status) return status;
    if (bucketCount == 0 || bucketCount > kMaxHashBuckets ||
        bloomSize == 0 || bloomSize > kMaxGnuBloomWords || bloomShift >= 64 ||
        symbolOffset > kMaxHashSymbols) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android DT_GNU_HASH dimensions are invalid or excessive");
    }

    const uint32_t hash = gnuHash(name);
    const uint64_t bloomAddress = hashAddress + 16;
    const uint64_t bloomIndex = (static_cast<uint64_t>(hash) / 64u) % bloomSize;
    if (multiplyWouldOverflow(bloomIndex, sizeof(uint64_t)) ||
        addWouldOverflow(bloomAddress, bloomIndex * sizeof(uint64_t))) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android DT_GNU_HASH bloom address overflows");
    }
    uint64_t bloomWord = 0;
    status = read64AtVirtual(bytes, elf, bloomAddress + bloomIndex * sizeof(uint64_t), bloomWord);
    if (!status) return status;
    const uint64_t bloomMask = (uint64_t{1} << (hash % 64u)) |
        (uint64_t{1} << ((hash >> bloomShift) % 64u));
    if ((bloomWord & bloomMask) != bloomMask) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android ELF symbol rejected by GNU hash bloom filter");
    }

    const uint64_t bloomBytes = static_cast<uint64_t>(bloomSize) * sizeof(uint64_t);
    if (addWouldOverflow(bloomAddress, bloomBytes)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android DT_GNU_HASH bloom table overflows");
    }
    const uint64_t bucketsAddress = bloomAddress + bloomBytes;
    const uint64_t bucketOffset = static_cast<uint64_t>(hash % bucketCount) * sizeof(uint32_t);
    uint32_t symbolIndex = 0;
    status = read32AtVirtual(bytes, elf, bucketsAddress + bucketOffset, symbolIndex);
    if (!status) return status;
    if (symbolIndex < symbolOffset) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android ELF symbol bucket is empty");
    }
    if (symbolIndex > kMaxHashSymbols) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android DT_GNU_HASH bucket symbol exceeds lookup limit");
    }

    const uint64_t bucketBytes = static_cast<uint64_t>(bucketCount) * sizeof(uint32_t);
    if (addWouldOverflow(bucketsAddress, bucketBytes)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android DT_GNU_HASH bucket table overflows");
    }
    const uint64_t chainsAddress = bucketsAddress + bucketBytes;
    uint32_t traversed = 0;
    for (;;) {
        if (++traversed > kMaxHashSymbols || symbolIndex > kMaxHashSymbols) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android DT_GNU_HASH chain exceeds lookup limit");
        }
        const uint64_t chainIndex = static_cast<uint64_t>(symbolIndex - symbolOffset);
        if (multiplyWouldOverflow(chainIndex, sizeof(uint32_t)) ||
            addWouldOverflow(chainsAddress, chainIndex * sizeof(uint32_t))) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android DT_GNU_HASH chain address overflows");
        }
        uint32_t chainHash = 0;
        status = read32AtVirtual(bytes, elf,
                                 chainsAddress + chainIndex * sizeof(uint32_t), chainHash);
        if (!status) return status;
        if ((chainHash | 1u) == (hash | 1u)) {
            AndroidElfDynamicSymbol candidate;
            status = readAndroidElfDynamicSymbol(bytes, elf, symbolIndex, candidate);
            if (!status) return status;
            if (candidate.name == name && isExportedDefinition(candidate)) {
                out = std::move(candidate);
                return core::Status::ok();
            }
        }
        if ((chainHash & 1u) != 0) break;
        ++symbolIndex;
    }
    return core::Status::error(core::StatusCode::NotFound,
                               "Android ELF symbol not present in DT_GNU_HASH chain");
}

void appendUnique(std::vector<std::string>& values, const std::string& value) {
    if (std::find(values.begin(), values.end(), value) == values.end()) values.push_back(value);
}

}  // namespace

void* MosaicAndroidPlatformSymbolResolver::resolve(std::string_view soname,
                                                   std::string_view symbol) const noexcept {
    if (soname == "libandroid.so") {
        if (void* address = resolveAndroidLibAndroidSymbol(symbol)) return address;
    }
    if (soname == "libnativewindow.so" && symbol.starts_with("ANativeWindow_")) {
        if (void* address = resolveAndroidLibAndroidSymbol(symbol)) return address;
    }

    const auto graphicsLibrary = classifyAndroidNativeGraphicsLibrary(soname);
    if (graphicsLibrary != AndroidNativeGraphicsLibrary::Unknown) {
        return resolveAndroidNativeGraphicsSymbol(graphicsLibrary, symbol);
    }
    return nullptr;
}

core::Status buildAndroidNativeLookupScope(const AndroidNativeLinkPlan& plan,
                                           size_t consumerLibraryIndex,
                                           AndroidNativeLookupScope& out) {
    out = {};
    if (consumerLibraryIndex >= plan.libraries.size()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android native symbol consumer index is outside link plan");
    }

    std::vector<bool> seen(plan.libraries.size(), false);
    std::queue<size_t> pending;
    pending.push(consumerLibraryIndex);
    seen[consumerLibraryIndex] = true;

    while (!pending.empty()) {
        const size_t index = pending.front();
        pending.pop();
        out.packagedLibraryIndices.push_back(index);
        for (const auto& dependency : plan.libraries[index].dependencies) {
            switch (dependency.kind) {
                case AndroidNativeDependencyKind::Packaged:
                    if (dependency.packagedLibraryIndex >= plan.libraries.size()) {
                        return core::Status::error(core::StatusCode::IntegrityFailure,
                                                   "Android packaged dependency index is outside link plan");
                    }
                    if (!seen[dependency.packagedLibraryIndex]) {
                        seen[dependency.packagedLibraryIndex] = true;
                        pending.push(dependency.packagedLibraryIndex);
                    }
                    break;
                case AndroidNativeDependencyKind::Platform:
                    appendUnique(out.platformLibraries, dependency.soname);
                    break;
                case AndroidNativeDependencyKind::Unresolved:
                    return core::Status::error(core::StatusCode::NotFound,
                                               "Android native symbol scope contains unresolved DT_NEEDED dependency");
            }
        }
    }
    return core::Status::ok();
}

core::Status lookupAndroidElfExport(std::span<const uint8_t> bytes,
                                    const AndroidElfInfo& elf,
                                    std::string_view name,
                                    AndroidElfDynamicSymbol& out) {
    out = {};
    if (name.empty() || name.find('\0') != std::string_view::npos) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Android native symbol name is empty or contains NUL");
    }
    if (!elf.dynamic.hasSymbolTable || !elf.dynamic.hasStringTable) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android ELF has no dynamic symbol/string table");
    }

    std::optional<uint64_t> sysvHashAddress;
    std::optional<uint64_t> gnuHashAddress;
    auto status = findDynamicHashTables(bytes, sysvHashAddress, gnuHashAddress);
    if (!status) return status;

    if (gnuHashAddress.has_value()) {
        status = lookupGnuHash(bytes, elf, *gnuHashAddress, name, out);
        if (status || status.code != core::StatusCode::NotFound || !sysvHashAddress.has_value()) {
            return status;
        }
    }
    return lookupSysvHash(bytes, elf, *sysvHashAddress, name, out);
}

core::Status resolveAndroidNativeSymbol(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibraryImageView> images,
    size_t consumerLibraryIndex,
    std::string_view name,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeResolvedSymbol& out) {
    out = {};
    AndroidNativeLookupScope scope;
    auto status = buildAndroidNativeLookupScope(plan, consumerLibraryIndex, scope);
    if (!status) return status;

    std::vector<const AndroidNativeLibraryImageView*> imageByPlanIndex(plan.libraries.size(), nullptr);
    for (const auto& image : images) {
        if (image.planLibraryIndex >= plan.libraries.size()) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android native image view references invalid plan index");
        }
        if (imageByPlanIndex[image.planLibraryIndex] != nullptr) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Android native image view duplicates one plan library");
        }
        imageByPlanIndex[image.planLibraryIndex] = &image;
    }

    for (const size_t libraryIndex : scope.packagedLibraryIndices) {
        const auto* image = imageByPlanIndex[libraryIndex];
        if (image == nullptr) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "Android native dependency has not been mapped into symbol namespace");
        }
        AndroidElfDynamicSymbol symbol;
        status = lookupAndroidElfExport(image->bytes, plan.libraries[libraryIndex].elf, name, symbol);
        if (!status) {
            if (status.code == core::StatusCode::NotFound) continue;
            return status;
        }
        if (addWouldOverflow(image->loadBias, symbol.value)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android native symbol address overflows load bias");
        }
        out.found = true;
        out.origin = AndroidNativeSymbolOrigin::Packaged;
        out.planLibraryIndex = libraryIndex;
        out.library = plan.libraries[libraryIndex].soname;
        out.symbol = std::move(symbol);
        out.address = image->loadBias + out.symbol.value;
        return core::Status::ok();
    }

    if (platformResolver != nullptr) {
        for (const auto& soname : scope.platformLibraries) {
            void* address = platformResolver->resolve(soname, name);
            if (address == nullptr) continue;
            out.found = true;
            out.origin = AndroidNativeSymbolOrigin::Platform;
            out.library = soname;
            out.address = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(address));
            return core::Status::ok();
        }
    }

    return core::Status::error(core::StatusCode::NotFound,
                               "Android native symbol is unresolved in dependency scope");
}

}  // namespace mosaic::android
