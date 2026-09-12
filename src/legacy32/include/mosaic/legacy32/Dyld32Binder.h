/*
 * Mosaic — classic dyld ARM32 binding.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic Legacy32 implementation. Binding is preparation-time only;
 * symbol lookup policy is supplied by the image/dependency loader.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/GuestAddressSpace.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::legacy32 {

enum class Dyld32BindStream : uint8_t {
    Regular = 0,
    Weak,
    Lazy,
};

struct Dyld32BindRequest {
    std::string_view symbolName;
    int32_t libraryOrdinal = 0;
    bool weakImport = false;
    bool nonWeakDefinition = false;
};

using Dyld32SymbolResolver = std::function<core::Status(
    const Dyld32BindRequest& request,
    uint32_t& runtimeAddress)>;

struct Dyld32BindReport {
    uint64_t opcodeBytes = 0;
    uint64_t bindOperations = 0;
    uint64_t symbolsResolved = 0;
};

class Dyld32Binder {
public:
    // Applies one classic dyld bind stream to an already materialized ARM32
    // image. `slide` affects only the bind location. The resolver returns the
    // final guest runtime address for the requested symbol; the binder applies
    // the stream addend after resolution.
    static core::Status apply(const std::string& path,
                              const loader::ImageInfo& image,
                              GuestAddressSpace& memory,
                              int64_t slide,
                              Dyld32BindStream stream,
                              const Dyld32SymbolResolver& resolver,
                              Dyld32BindReport* report = nullptr);
};

}  // namespace mosaic::legacy32
