/*
 * Mosaic — XEC translation cache
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/XECTranslationCache.h>

#include <algorithm>
#include <exception>
#include <limits>
#include <mutex>

namespace mosaic::exec {
namespace {

constexpr uint64_t kFNVOffset = 1469598103934665603ULL;
constexpr uint64_t kFNVPrime = 1099511628211ULL;

void hashByte(uint64_t& hash, uint8_t value) noexcept {
    hash ^= value;
    hash *= kFNVPrime;
}

void hashU32(uint64_t& hash, uint32_t value) noexcept {
    for (uint32_t shift = 0; shift < 32; shift += 8)
        hashByte(hash, static_cast<uint8_t>((value >> shift) & 0xffU));
}

void hashU64(uint64_t& hash, uint64_t value) noexcept {
    for (uint32_t shift = 0; shift < 64; shift += 8)
        hashByte(hash, static_cast<uint8_t>((value >> shift) & 0xffU));
}

}  // namespace

XECTranslationCache::XECTranslationCache(XECTranslationCacheLimits limits) : limits_(limits) {
    if (limits_.maxBlocks == 0) limits_.maxBlocks = 1;
    if (limits_.maxInstructions == 0) limits_.maxInstructions = 1;
}

uint64_t XECTranslationCache::hashXIR(
    std::span<const XIRInstruction> instructions) noexcept {
    uint64_t hash = kFNVOffset;
    hashU64(hash, static_cast<uint64_t>(instructions.size()));
    for (const auto& instruction : instructions) {
        hashU32(hash, instruction.opcode);
        hashU32(hash, instruction.destination);
        hashU32(hash, instruction.source0);
        hashU32(hash, instruction.source1);
        hashU64(hash, instruction.immediate);
    }
    return hash;
}

bool XECTranslationCache::insert(XECBlockKey key,
                                 std::span<const XIRInstruction> instructions,
                                 std::string& diagnostic) {
    diagnostic.clear();
    if (instructions.empty()) {
        diagnostic = "cannot cache an empty XIR translation";
        return false;
    }
    if (instructions.size() > limits_.maxInstructions) {
        diagnostic = "XIR translation exceeds cache instruction limit";
        return false;
    }

    std::shared_ptr<XIRTranslation> candidate;
    try {
        candidate = std::make_shared<XIRTranslation>();
        candidate->key = key;
        candidate->instructions.assign(instructions.begin(), instructions.end());
        candidate->profile = analyzeXIR(candidate->instructions);
        candidate->contentHash = hashXIR(candidate->instructions);
    } catch (const std::exception&) {
        diagnostic = "failed to allocate XIR translation cache entry";
        return false;
    }

    std::unique_lock lock(mutex_);
    if (blocks_.find(key) != blocks_.end()) {
        diagnostic = "XIR translation key already exists";
        return false;
    }
    if (blocks_.size() >= limits_.maxBlocks) {
        diagnostic = "XIR translation cache block capacity reached";
        return false;
    }
    if (instructionCount_ > limits_.maxInstructions - candidate->instructions.size()) {
        diagnostic = "XIR translation cache instruction capacity reached";
        return false;
    }

    try {
        const auto [_, inserted] = blocks_.emplace(key, candidate);
        if (!inserted) {
            diagnostic = "XIR translation key already exists";
            return false;
        }
    } catch (const std::exception&) {
        diagnostic = "failed to insert XIR translation cache entry";
        return false;
    }

    instructionCount_ += candidate->instructions.size();
    return true;
}

std::shared_ptr<const XIRTranslation> XECTranslationCache::find(XECBlockKey key) const {
    std::shared_lock lock(mutex_);
    const auto found = blocks_.find(key);
    return found == blocks_.end() ? nullptr : found->second;
}

bool XECTranslationCache::erase(XECBlockKey key) {
    std::unique_lock lock(mutex_);
    const auto found = blocks_.find(key);
    if (found == blocks_.end()) return false;
    instructionCount_ -= found->second->instructions.size();
    blocks_.erase(found);
    return true;
}

size_t XECTranslationCache::eraseAddress(uint64_t guestAddress) {
    std::unique_lock lock(mutex_);
    size_t erased = 0;
    for (auto it = blocks_.begin(); it != blocks_.end();) {
        if (it->first.guestAddress != guestAddress) {
            ++it;
            continue;
        }
        instructionCount_ -= it->second->instructions.size();
        it = blocks_.erase(it);
        ++erased;
    }
    return erased;
}

void XECTranslationCache::clear() {
    std::unique_lock lock(mutex_);
    blocks_.clear();
    instructionCount_ = 0;
}

XECTranslationCacheSnapshot XECTranslationCache::snapshot() const {
    std::shared_lock lock(mutex_);
    return {
        .blockCount = blocks_.size(),
        .instructionCount = instructionCount_,
        .maxBlocks = limits_.maxBlocks,
        .maxInstructions = limits_.maxInstructions,
    };
}

}  // namespace mosaic::exec
