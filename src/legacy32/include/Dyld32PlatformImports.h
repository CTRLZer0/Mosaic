/*
 * Mosaic — deterministic virtual imports for historical iOS platform images.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Legacy32 never loads ARM64 system frameworks into guest ARM32 memory and it
 * never generates runtime code. Platform imports are instead rebound during
 * preparation to deterministic, non-mapped 32-bit tokens. The isolated runner
 * may service only tokens present in this registry; every other indirect target
 * must still resolve to an immutable AOT32 block.
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Status.h>
#include <Dyld32Binder.h>

namespace mosaic::legacy32 {

enum class Dyld32PlatformImportKind : uint8_t { Token = 0, Data };

struct Dyld32PlatformImport {
    uint32_t guestAddress = 0;
    std::string installName;
    std::string symbolName;
    bool weakImport = false;
    Dyld32PlatformImportKind kind = Dyld32PlatformImportKind::Token;
};

class Dyld32PlatformImportRegistry {
public:
    // Keep this range outside dependency placement (which ends at 0xf0000000)
    // and below generation-local proxy handles (0xf8000000+). Tokens are never
    // mapped, so accidental guest dereferences fail instead of exposing host RAM.
    static constexpr uint32_t kDataAddressStart = 0xf0000000U;
    static constexpr uint32_t kDataAddressEndExclusive = 0xf0800000U;
    static constexpr uint32_t kAddressStart = 0xf1000000U;
    static constexpr uint32_t kAddressEndExclusive = 0xf8000000U;
    static constexpr uint32_t kAddressStride = 4U;
    static constexpr uint32_t kDataAddressStride = 32U;

    static bool isPlatformPath(std::string_view guestPath);

    core::Status resolve(std::string_view installName,
                         const Dyld32BindRequest& request,
                         uint32_t& guestAddress);

    void setAuthoritativeKinds(std::unordered_map<std::string, Dyld32PlatformImportKind> kinds);

    const Dyld32PlatformImport* find(uint32_t guestAddress) const;
    const std::vector<Dyld32PlatformImport>& entries() const { return entries_; }
    bool owns(uint32_t guestAddress) const { return find(guestAddress) != nullptr; }
    bool ownsCallable(uint32_t guestAddress) const {
        const auto* entry = find(guestAddress);
        return entry != nullptr && entry->kind == Dyld32PlatformImportKind::Token;
    }

private:
    static std::string key(std::string_view installName,
                           std::string_view symbolName);

    std::vector<Dyld32PlatformImport> entries_;
    std::unordered_map<std::string, size_t> indexByKey_;
    std::unordered_map<uint32_t, size_t> indexByAddress_;
    std::unordered_map<std::string, Dyld32PlatformImportKind> authoritativeKinds_;
    uint32_t nextTokenAddress_ = kAddressStart;
    uint32_t nextDataAddress_ = kDataAddressStart;
};

}  // namespace mosaic::legacy32
