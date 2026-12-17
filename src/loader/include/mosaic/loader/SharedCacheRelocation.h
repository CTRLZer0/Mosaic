/*
 * Mosaic — shared-cache extracted Mach-O relocation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: reconstruct dyld shared-cache v5 slide pointers, GOT/auth stub
 * bindings and selector-string blobs for images extracted from a dyld shared
 * cache. Requires the per-image `.mosaic-slideinfo` sidecar emitted by the
 * fixture extractor; fail closed when it is absent or malformed.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>
#include <mosaic/loader/ChainedFixups.h>

namespace mosaic::loader {

// Resolves a preferred cache address inside another shared-cache guest image
// that has already been materialized at a runtime load address.
using SharedCacheGuestImageResolver = std::function<std::optional<uint64_t>(
    std::string_view libraryInstallName, uint64_t preferredAddress)>;

class SharedCacheRelocation {
public:
    static std::string sidecarPathForImage(const std::string& imagePath);

    core::Status apply(const std::string& path, MappedImage& image,
                       const SymbolResolver& resolver, ChainedFixupsInfo& out,
                       const AuthenticatedPointerSigner& pointerSigner = {},
                       const SharedCacheGuestImageResolver& guestImageResolver = {}) const;
};

}  // namespace mosaic::loader
