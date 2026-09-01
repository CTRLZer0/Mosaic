/*
 * Mosaic — production ARM32 -> AArch64 AOT compilation pipeline.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. See docs/legacy32/PROVENANCE.md.
 */
#include <mosaic/legacy32/AOT32Compiler.h>

#include <mosaic/legacy32/AOT32Linker.h>
#include <mosaic/legacy32/AOT32SeedDiscovery.h>
#include <mosaic/legacy32/ImageLoader.h>
#include <mosaic/loader/MachO32Exports.h>

namespace mosaic::legacy32 {
namespace {

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

}  // namespace

core::Status AOT32Compiler::compileExecutable(const std::string& sourcePath,
                                               const AOT32CompileConfig& config,
                                               AOT32Artifact& artifact,
                                               AOT32CompileReport* report) {
    artifact = {};
    if (report != nullptr) *report = {};

    auto status = config.registers.validate();
    if (!status) return status;

    GuestAddressSpace memory;
    ImageLoader imageLoader(memory);
    LoadedImage loaded;
    status = imageLoader.loadExecutable(sourcePath, loaded);
    if (!status) return status;

    // Keep export-trie parsing in the preparation pipeline rather than runtime.
    // ImageInfo already contains the bounded LC_DYLD_EXPORTS_TRIE range selected
    // by MachO32Inspector; this stage resolves it into normalized symbols.
    if (config.discoverExports) {
        status = loader::MachO32Exports::decode(sourcePath, loaded.image);
        if (!status) return status;
    }

    // AOT execution cannot guess instruction mode. LC_UNIXTHREAD carries CPSR;
    // LC_MAIN is accepted only when another trusted static source identifies
    // the exact entry and ImageLoader has synthesized an initial state from it.
    if (!loaded.initialThreadState.has_value()) {
        return unsupported("AOT32 cannot prove ARM/Thumb mode for executable entry point");
    }
    if (loaded.initialThreadState->pc != loaded.entryAddress) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "AOT32 initial thread PC disagrees with loaded entry point");
    }

    const AOT32BlockMode entryMode = loaded.initialThreadState->thumb()
        ? AOT32BlockMode::Thumb
        : AOT32BlockMode::Arm;
    const AOT32BlockKey entry{loaded.entryAddress, entryMode};

    AOT32GraphBuildConfig graphConfig = config.graph;
    const size_t callerSeedCount = graphConfig.staticSeeds.size();

    size_t functionStartSeedCount = 0;
    if (config.discoverFunctionStarts) {
        const size_t before = graphConfig.staticSeeds.size();
        status = AOT32SeedDiscovery::appendFunctionStarts(
            loaded.image, graphConfig.staticSeeds);
        if (!status) return status;
        functionStartSeedCount = graphConfig.staticSeeds.size() - before;
    }

    size_t exportSeedCount = 0;
    if (config.discoverExports) {
        const size_t before = graphConfig.staticSeeds.size();
        status = AOT32SeedDiscovery::appendExports(loaded.image,
                                                   graphConfig.staticSeeds);
        if (!status) return status;
        exportSeedCount = graphConfig.staticSeeds.size() - before;
    }

    size_t moduleInitializerSeedCount = 0;
    if (config.discoverModuleInitializers) {
        const size_t before = graphConfig.staticSeeds.size();
        status = AOT32SeedDiscovery::appendModuleInitializers(
            memory, loaded.image, graphConfig.staticSeeds);
        if (!status) return status;
        moduleInitializerSeedCount = graphConfig.staticSeeds.size() - before;
    }

    ObjC32MetadataReport objcMetadata;
    size_t objectiveCIMPSeedCount = 0;
    if (config.discoverObjectiveCIMPs) {
        const size_t before = graphConfig.staticSeeds.size();
        status = AOT32SeedDiscovery::appendObjectiveCIMPs(
            memory, loaded.image, graphConfig.staticSeeds, &objcMetadata);
        if (!status) return status;
        objectiveCIMPSeedCount = graphConfig.staticSeeds.size() - before;
    }

    AOT32CompiledGraph graph;
    status = AOT32GraphBuilder::build(memory, entry, graphConfig,
                                      config.registers, graph);
    if (!status) return status;

    AOT32LinkConfig linkConfig;
    linkConfig.sourceArchitecture = loaded.image.architecture;
    linkConfig.guestPreferredBase = loaded.preferredBaseAddress;
    status = AOT32Linker::link(graph, config.registers, linkConfig, artifact);
    if (!status) return status;

    status = AOT32Image::validate(artifact);
    if (!status) {
        artifact = {};
        return status;
    }

    if (report != nullptr) {
        report->guestEntryPoint = entry.guestPC;
        report->entryMode = entry.mode;
        report->callerSeedCount = callerSeedCount;
        report->functionStartSeedCount = functionStartSeedCount;
        report->exportSeedCount = exportSeedCount;
        report->moduleInitializerSeedCount = moduleInitializerSeedCount;
        report->objectiveCIMPSeedCount = objectiveCIMPSeedCount;
        report->totalStaticSeedCount = graphConfig.staticSeeds.size();
        report->compiledBlockCount = graph.blocks.size();
        report->objectiveCMetadata = objcMetadata;
    }
    return core::Status::ok();
}

core::Status AOT32Compiler::compileExecutableToFile(
    const std::string& sourcePath,
    const std::string& artifactPath,
    const AOT32CompileConfig& config,
    AOT32CompileReport* report) {
    AOT32Artifact artifact;
    auto status = compileExecutable(sourcePath, config, artifact, report);
    if (!status) return status;
    return AOT32Image::write(artifactPath, artifact);
}

}  // namespace mosaic::legacy32
