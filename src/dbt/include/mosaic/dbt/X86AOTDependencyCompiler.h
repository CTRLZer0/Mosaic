/*
 * Mosaic — x86-64 AOT dependency-graph compiler.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Darwin/Mach-O producer that composes generic loader dependency/fixup
 * services, the shared guest address planner and generic AOT graph manifest.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/aot/AOTDependencyManifest.h>
#include <mosaic/core/Status.h>
#include <mosaic/dbt/X86AOTCompiler.h>
#include <mosaic/loader/MachODependencyGraph.h>

namespace mosaic::dbt {

struct X86AOTDependencyCompileOptions {
    std::vector<std::string> searchRoots;
    uint64_t imageAlignment = 0x4000;
    uint64_t bridgeAlignment = 0x10;
};

struct X86AOTDependencyCompileReport {
    loader::MachODependencyGraphReport dependencyGraph;
    std::vector<X86AOTCompileReport> imageReports;
    size_t privateImageCount = 0;
    size_t externalFunctionBridgeCount = 0;
    size_t unsupportedExternalDataImportCount = 0;
    size_t unresolvedRequiredImportCount = 0;
};

struct X86AOTDependencyCompileResult {
    aot::AOTDependencyManifestData manifest;
    X86AOTDependencyCompileReport report;
};

class X86AOTDependencyCompiler {
public:
    /// Builds a complete graph inside an unpublished staging directory.
    /// The caller owns directory publication/cache transaction semantics.
    core::Status compileUnpublished(
        const std::string& rootExecutablePath,
        const std::string& stagingDirectory,
        const X86AOTDependencyCompileOptions& options,
        X86AOTDependencyCompileResult& result) const;
};

}  // namespace mosaic::dbt
