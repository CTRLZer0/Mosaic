/*
 * Mosaic — ARM32 dyld dependency path resolution.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic Legacy32 implementation. This component is lexical only: it
 * never touches the host filesystem and therefore remains reusable by Mosaic
 * VFS, staging and dependency-graph code.
 */
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>

namespace mosaic::legacy32 {

struct Dyld32PathContext {
    // Absolute guest paths to the main executable and the image containing the
    // dependency command being resolved.
    std::string executablePath;
    std::string loaderPath;

    // LC_RPATH entries in load-command order. Entries may already be expanded
    // absolute paths inherited from an upstream loader. @rpath resolution
    // preserves order and emits deterministic deduplicated candidates.
    std::vector<std::string> runPaths;
};

class Dyld32PathResolver {
public:
    // Canonicalizes an absolute path in the guest dyld namespace. This is a
    // lexical operation only and is therefore safe to use as a stable graph key
    // without consulting host filesystem state or resolving symlinks.
    static core::Status canonicalGuestPath(std::string_view path,
                                           std::string& out);

    // Expands one image's run-path stack into guest absolute paths. This is
    // useful when carrying LC_RPATH state into recursively loaded dependencies:
    // @loader_path is resolved relative to the image that declared it, once.
    static core::Status expandedRunPaths(const Dyld32PathContext& context,
                                         std::vector<std::string>& out);

    // Expands a Mach-O dependency install name into guest absolute-path
    // candidates. The caller decides which candidate exists in the staged/VFS
    // image graph; this function never consults host filesystem state.
    static core::Status candidates(std::string_view installName,
                                   const Dyld32PathContext& context,
                                   std::vector<std::string>& out);
};

}  // namespace mosaic::legacy32
