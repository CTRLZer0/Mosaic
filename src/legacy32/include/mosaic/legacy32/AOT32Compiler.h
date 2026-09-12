/*
 * Mosaic — production ARM32 -> AArch64 AOT compilation pipeline.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. See docs/legacy32/PROVENANCE.md.
 *
 * Module: owns the complete preparation order from validated ARM32 Mach-O to
 * immutable AOT32 artifact. Runtime execution never enters this component.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/legacy32/AOT32AArch64Emitter.h>
#include <mosaic/legacy32/AOT32Diagnostics.h>
#include <mosaic/legacy32/AOT32GraphBuilder.h>
#include <mosaic/legacy32/AOT32Image.h>
#include <mosaic/legacy32/Dyld32ImageSetLoader.h>
#include <mosaic/legacy32/ObjC32MetadataScanner.h>

namespace mosaic::legacy32 {

struct AOT32CompileConfig {
    AOT32GraphBuildConfig graph;
    AOT32RegisterMap registers = AOT32RegisterMap::mosaicDefault();

    bool discoverFunctionStarts = true;
    bool discoverExports = true;
    bool discoverModuleInitializers = true;
    bool discoverObjectiveCIMPs = true;
};

struct AOT32CompileReport {
    uint32_t guestEntryPoint = 0;
    AOT32BlockMode entryMode = AOT32BlockMode::Arm;
    size_t loadedImageCount = 1;
    size_t callerSeedCount = 0;
    size_t functionStartSeedCount = 0;
    size_t exportSeedCount = 0;
    size_t moduleInitializerSeedCount = 0;
    size_t objectiveCIMPSeedCount = 0;
    size_t totalStaticSeedCount = 0;
    size_t compiledBlockCount = 0;
    uint64_t dyldBindOperationCount = 0;
    ObjC32MetadataReport objectiveCMetadata;

    // Diagnostic-only metadata. Duplicate keys are retained when independent
    // sources prove the same target, making compatibility reports explain why
    // a block was expected to exist without affecting artifact lookup/hot paths.
    std::vector<AOT32SeedProvenanceRecord> seedProvenance;
};

class AOT32Compiler {
public:
    // Compile one already self-contained ARMv7/ARMv7s executable. This remains
    // useful for focused contracts and dependency-free research binaries.
    static core::Status compileExecutable(const std::string& sourcePath,
                                          const AOT32CompileConfig& config,
                                          AOT32Artifact& artifact,
                                          AOT32CompileReport* report = nullptr);

    static core::Status compileExecutableToFile(const std::string& sourcePath,
                                                const std::string& artifactPath,
                                                const AOT32CompileConfig& config,
                                                AOT32CompileReport* report = nullptr);

    // Full process-image compiler. Resolves the recursive ARM32 dylib graph,
    // deterministically slides images, applies all preparation-time rebase/bind
    // work, discovers targets across every image and emits one immutable .mo32
    // artifact containing the complete translated process code set.
    static core::Status compileImageSet(const std::string& mainSourcePath,
                                        const std::string& mainGuestPath,
                                        const Dyld32ImageLocator& locator,
                                        const Dyld32ImageSetConfig& imageSetConfig,
                                        const AOT32CompileConfig& config,
                                        AOT32Artifact& artifact,
                                        AOT32CompileReport* report = nullptr);

    static core::Status compileImageSetToFile(
        const std::string& mainSourcePath,
        const std::string& mainGuestPath,
        const Dyld32ImageLocator& locator,
        const Dyld32ImageSetConfig& imageSetConfig,
        const std::string& artifactPath,
        const AOT32CompileConfig& config,
        AOT32CompileReport* report = nullptr);
};

}  // namespace mosaic::legacy32
