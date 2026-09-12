/*
 * Mosaic — deterministic virtual imports for historical iOS platform images.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Dyld32PlatformImports.h>

#include <limits>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool startsWith(std::string_view value, std::string_view prefix) {
    return value.size() >= prefix.size() &&
           value.substr(0U, prefix.size()) == prefix;
}

}  // namespace

bool Dyld32PlatformImportRegistry::isPlatformPath(std::string_view guestPath) {
    // Historical iOS binaries use absolute install names for public/private
    // frameworks and libSystem family dylibs. Embedded @rpath dependencies stay
    // on the normal recursive ARM32 image path and are never classified here.
    return startsWith(guestPath, "/System/Library/Frameworks/") ||
           startsWith(guestPath, "/System/Library/PrivateFrameworks/") ||
           startsWith(guestPath, "/usr/lib/");
}

std::string Dyld32PlatformImportRegistry::key(std::string_view installName,
                                               std::string_view symbolName) {
    std::string value;
    value.reserve(installName.size() + symbolName.size() + 1U);
    value.append(installName);
    value.push_back('\0');
    value.append(symbolName);
    return value;
}

core::Status Dyld32PlatformImportRegistry::resolve(
    std::string_view installName,
    const Dyld32BindRequest& request,
    uint32_t& guestAddress) {
    guestAddress = 0U;
    if (!isPlatformPath(installName)) {
        return invalid("Legacy32 platform import resolver received a non-platform install name");
    }
    if (request.symbolName.empty()) {
        return invalid("Legacy32 platform import has an empty symbol name");
    }

    const std::string importKey = key(installName, request.symbolName);
    if (const auto existing = indexByKey_.find(importKey);
        existing != indexByKey_.end()) {
        const auto& entry = entries_[existing->second];
        if (request.weakImport && !entry.weakImport) {
            // A strong observation is strictly more informative than weak; do
            // not downgrade the canonical record when a later weak bind sees it.
        }
        guestAddress = entry.guestAddress;
        return core::Status::ok();
    }

    const uint64_t index = entries_.size();
    const uint64_t address = static_cast<uint64_t>(kAddressStart) +
                             index * kAddressStride;
    if (address >= kAddressEndExclusive ||
        address > std::numeric_limits<uint32_t>::max()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Legacy32 platform import token range is exhausted");
    }

    Dyld32PlatformImport entry;
    entry.guestAddress = static_cast<uint32_t>(address);
    entry.installName.assign(installName);
    entry.symbolName.assign(request.symbolName);
    entry.weakImport = request.weakImport;

    const size_t entryIndex = entries_.size();
    entries_.push_back(entry);
    indexByKey_.emplace(importKey, entryIndex);
    indexByAddress_.emplace(entry.guestAddress, entryIndex);
    guestAddress = entry.guestAddress;
    return core::Status::ok();
}

const Dyld32PlatformImport* Dyld32PlatformImportRegistry::find(
    uint32_t guestAddress) const {
    const auto found = indexByAddress_.find(guestAddress);
    if (found == indexByAddress_.end()) return nullptr;
    if (found->second >= entries_.size()) return nullptr;
    return &entries_[found->second];
}

}  // namespace mosaic::legacy32
