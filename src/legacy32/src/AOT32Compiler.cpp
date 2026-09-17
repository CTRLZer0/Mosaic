/*
 * Mosaic — production ARM32 -> AArch64 AOT compilation pipeline.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Original Mosaic AOT32 work. See docs/legacy32/PROVENANCE.md.
 */
#include <AOT32Compiler.h>

#include <limits>
#include <utility>

#include <AOT32Linker.h>
#include <AOT32SeedDiscovery.h>
#include <ImageLoader.h>
#include <mosaic/loader/MachO32Exports.h>

namespace mosaic::legacy32 {
namespace {

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addSize(size_t value, size_t& total) {
    if (value > std::numeric_limits<size_t>::max() - total) return false;
    total += value;
    return true;
}

bool addU64(uint64_t value, uint64_t& total) {
    if (value > std::numeric_limits<uint64_t>::max() - total) return false;
    total += value;
    return true;
}

core::Status accumulateObjCReport(ObjC32MetadataReport& total,
                                  const ObjC32MetadataReport& value) {
    if (!addSize(value.classListEntries, total.classListEntries) ||
        !addSize(value.categoryListEntries, total.categoryListEntries) ||
        !addSize(value.classObjectsVisited, total.classObjectsVisited) ||
        !addSize(value.methodListsVisited, total.methodListsVisited) ||
        !addSize(value.methodsVisited, total.methodsVisited)) {
        return invalid("AOT32 Objective-C metadata report counters overflow");
    }
    return core::Status::ok();
}

void recordRange(const AOT32GraphBuildConfig& graph,
                 size_t begin,
                 AOT32SeedSource source,
                 size_t imageIndex,
                 const std::string& imagePath,
                 std::vector<AOT32SeedProvenanceRecord>& provenance) {
    AOT32Diagnostics::recordSeedRange(
        std::span<const AOT32BlockKey>(graph.staticSeeds), begin,
        graph.staticSeeds.size(), source, imageIndex, imagePath, provenance);
}

core::Status proveImageSetEntry(const Dyld32LoadedImageSet& loaded,
                                Arm32State& initial,
                                AOT32BlockKey& entry) {
    if (loaded.graph.nodes.empty() || loaded.images.empty()) {
        return invalid("AOT32 image set has no main image");
    }

    if (loaded.initialThreadState.has_value()) {
        initial = *loaded.initialThreadState;
        if (initial.pc != loaded.entryAddress) {
            return invalid("AOT32 initial thread PC disagrees with image-set entry point");
        }
        entry = {initial.pc,
                 initial.thumb() ? AOT32BlockMode::Thumb : AOT32BlockMode::Arm};
        return core::Status::ok();
    }

    const auto& mainImage = loaded.graph.nodes[loaded.graph.mainNode].image;
    for (const auto& function : mainImage.functionStarts) {
        if (function.address > std::numeric_limits<uint32_t>::max()) continue;
        if (static_cast<uint32_t>(function.address) != loaded.entryAddress) continue;
        initial = {};
        initial.pc = loaded.entryAddress;
        initial.setThumb(function.thumb);
        entry = {initial.pc,
                 function.thumb ? AOT32BlockMode::Thumb : AOT32BlockMode::Arm};
        return core::Status::ok();
    }

    return unsupported("AOT32 cannot prove ARM/Thumb mode for image-set entry point");
}

core::Status linkAndValidate(const GuestAddressSpace& memory,
                             AOT32BlockKey entry,
                             AOT32GraphBuildConfig graphConfig,
                             const AOT32RegisterMap& registers,
                             loader::Architecture sourceArchitecture,
                             uint32_t guestPreferredBase,
                             AOT32Artifact& artifact,
                             size_t& compiledBlockCount,
                             std::vector<AOT32SeedProvenanceRecord>* provenance) {
    AOT32CompiledGraph graph;
    auto status = AOT32GraphBuilder::build(memory, entry, graphConfig,
                                           registers, graph);
    if (!status) return status;

    if (provenance != nullptr) {
        AOT32Diagnostics::completeGraphProvenance(graph, *provenance);
    }

    AOT32LinkConfig linkConfig;
    linkConfig.sourceArchitecture = sourceArchitecture;
    linkConfig.guestPreferredBase = guestPreferredBase;
    status = AOT32Linker::link(graph, registers, linkConfig, artifact);
    if (!status) return status;

    status = AOT32Image::validate(artifact);
    if (!status) {
        artifact = {};
        return status;
    }
    compiledBlockCount = graph.blocks.size();
    return core::Status::ok();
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

    if (config.discoverExports) {
        status = loader::MachO32Exports::decode(sourcePath, loaded.image);
        if (!status) return status;
    }

    if (!loaded.initialThreadState.has_value()) {
        return unsupported("AOT32 cannot prove ARM/Thumb mode for executable entry point");
    }
    if (loaded.initialThreadState->pc != loaded.entryAddress) {
        return invalid("AOT32 initial thread PC disagrees with loaded entry point");
    }

    const AOT32BlockMode entryMode = loaded.initialThreadState->thumb()
        ? AOT32BlockMode::Thumb
        : AOT32BlockMode::Arm;
    const AOT32BlockKey entry{loaded.entryAddress, entryMode};

    AOT32GraphBuildConfig graphConfig = config.graph;
    const size_t callerSeedCount = graphConfig.staticSeeds.size();
    std::vector<AOT32SeedProvenanceRecord> provenance;
    AOT32Diagnostics::recordSeedRange(
        std::span<const AOT32BlockKey>(graphConfig.staticSeeds), 0U,
        callerSeedCount, AOT32SeedSource::Caller, 0U, sourcePath, provenance);

    size_t functionStartSeedCount = 0U;
    if (config.discoverFunctionStarts) {
        const size_t before = graphConfig.staticSeeds.size();
        status = AOT32SeedDiscovery::appendFunctionStarts(
            loaded.image, graphConfig.staticSeeds);
        if (!status) return status;
        functionStartSeedCount = graphConfig.staticSeeds.size() - before;
        recordRange(graphConfig, before, AOT32SeedSource::FunctionStart,
                    0U, sourcePath, provenance);
    }

    size_t exportSeedCount = 0U;
    if (config.discoverExports) {
        const size_t before = graphConfig.staticSeeds.size();
        status = AOT32SeedDiscovery::appendExports(loaded.image,
                                                   graphConfig.staticSeeds);
        if (!status) return status;
        exportSeedCount = graphConfig.staticSeeds.size() - before;
        recordRange(graphConfig, before, AOT32SeedSource::Export,
                    0U, sourcePath, provenance);
    }

    size_t symbolStubSeedCount = 0U;
    if (config.discoverSymbolStubs) {
        const size_t before = graphConfig.staticSeeds.size();
        status = AOT32SeedDiscovery::appendSymbolStubs(
            sourcePath, loaded.image, graphConfig.staticSeeds);
        if (!status) return status;
        symbolStubSeedCount = graphConfig.staticSeeds.size() - before;
        recordRange(graphConfig, before, AOT32SeedSource::SymbolStub,
                    0U, sourcePath, provenance);
    }

    size_t moduleInitializerSeedCount = 0U;
    if (config.discoverModuleInitializers) {
        const size_t before = graphConfig.staticSeeds.size();
        status = AOT32SeedDiscovery::appendModuleInitializers(
            memory, loaded.image, graphConfig.staticSeeds);
        if (!status) return status;
        moduleInitializerSeedCount = graphConfig.staticSeeds.size() - before;
        recordRange(graphConfig, before, AOT32SeedSource::ModuleInitializer,
                    0U, sourcePath, provenance);
    }

    ObjC32MetadataReport objcMetadata;
    size_t objectiveCIMPSeedCount = 0U;
    if (config.discoverObjectiveCIMPs) {
        const size_t before = graphConfig.staticSeeds.size();
        status = AOT32SeedDiscovery::appendObjectiveCIMPs(
            memory, loaded.image, graphConfig.staticSeeds, &objcMetadata);
        if (!status) return status;
        objectiveCIMPSeedCount = graphConfig.staticSeeds.size() - before;
        recordRange(graphConfig, before, AOT32SeedSource::ObjectiveCIMP,
                    0U, sourcePath, provenance);
    }

    size_t compiledBlockCount = 0U;
    status = linkAndValidate(memory, entry, graphConfig, config.registers,
                             loaded.image.architecture,
                             loaded.preferredBaseAddress,
                             artifact, compiledBlockCount, &provenance);
    if (!status) return status;

    if (report != nullptr) {
        report->guestEntryPoint = entry.guestPC;
        report->entryMode = entry.mode;
        report->loadedImageCount = 1U;
        report->callerSeedCount = callerSeedCount;
        report->functionStartSeedCount = functionStartSeedCount;
        report->exportSeedCount = exportSeedCount;
        report->symbolStubSeedCount = symbolStubSeedCount;
        report->moduleInitializerSeedCount = moduleInitializerSeedCount;
        report->objectiveCIMPSeedCount = objectiveCIMPSeedCount;
        report->totalStaticSeedCount = graphConfig.staticSeeds.size();
        report->compiledBlockCount = compiledBlockCount;
        report->dyldBindOperationCount = 0U;
        report->objectiveCMetadata = objcMetadata;
        report->seedProvenance = std::move(provenance);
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

core::Status AOT32Compiler::compileImageSet(
    const std::string& mainSourcePath,
    const std::string& mainGuestPath,
    const Dyld32ImageLocator& locator,
    const Dyld32ImageSetConfig& imageSetConfig,
    const AOT32CompileConfig& config,
    AOT32Artifact& artifact,
    AOT32CompileReport* report) {
    artifact = {};
    if (report != nullptr) *report = {};

    auto status = config.registers.validate();
    if (!status) return status;

    GuestAddressSpace memory;
    Dyld32LoadedImageSet loaded;
    status = Dyld32ImageSetLoader::load(
        mainSourcePath, mainGuestPath, locator, memory, imageSetConfig, loaded);
    if (!status) return status;
    if (loaded.graph.nodes.size() != loaded.images.size() ||
        loaded.graph.nodes.size() != loaded.layouts.size() ||
        loaded.graph.nodes.size() != loaded.binds.size() ||
        loaded.graph.mainNode >= loaded.graph.nodes.size()) {
        return invalid("AOT32 image-set loader returned inconsistent image tables");
    }

    Arm32State initial;
    AOT32BlockKey entry;
    status = proveImageSetEntry(loaded, initial, entry);
    if (!status) return status;

    AOT32GraphBuildConfig graphConfig = config.graph;
    const size_t callerSeedCount = graphConfig.staticSeeds.size();
    std::vector<AOT32SeedProvenanceRecord> provenance;
    AOT32Diagnostics::recordSeedRange(
        std::span<const AOT32BlockKey>(graphConfig.staticSeeds), 0U,
        callerSeedCount, AOT32SeedSource::Caller, loaded.graph.mainNode,
        mainSourcePath, provenance);

    size_t functionStartSeedCount = 0U;
    size_t exportSeedCount = 0U;
    size_t symbolStubSeedCount = 0U;
    size_t moduleInitializerSeedCount = 0U;
    size_t objectiveCIMPSeedCount = 0U;
    ObjC32MetadataReport objcMetadata;

    for (size_t imageIndex = 0U; imageIndex < loaded.graph.nodes.size(); ++imageIndex) {
        const auto& node = loaded.graph.nodes[imageIndex];
        const auto& image = node.image;
        const int64_t slide = loaded.layouts[imageIndex].slide;

        if (config.discoverFunctionStarts) {
            const size_t before = graphConfig.staticSeeds.size();
            status = AOT32SeedDiscovery::appendFunctionStarts(
                image, slide, graphConfig.staticSeeds);
            if (!status) return status;
            if (!addSize(graphConfig.staticSeeds.size() - before,
                         functionStartSeedCount)) {
                return invalid("AOT32 function-start report count overflows");
            }
            recordRange(graphConfig, before, AOT32SeedSource::FunctionStart,
                        imageIndex, node.guestPath, provenance);
        }

        if (config.discoverExports) {
            const size_t before = graphConfig.staticSeeds.size();
            status = AOT32SeedDiscovery::appendExports(
                image, slide, graphConfig.staticSeeds);
            if (!status) return status;
            if (!addSize(graphConfig.staticSeeds.size() - before, exportSeedCount)) {
                return invalid("AOT32 export report count overflows");
            }
            recordRange(graphConfig, before, AOT32SeedSource::Export,
                        imageIndex, node.guestPath, provenance);
        }

        if (config.discoverSymbolStubs) {
            const size_t before = graphConfig.staticSeeds.size();
            status = AOT32SeedDiscovery::appendSymbolStubs(
                node.sourcePath, image, slide, graphConfig.staticSeeds);
            if (!status) return status;
            if (!addSize(graphConfig.staticSeeds.size() - before, symbolStubSeedCount)) {
                return invalid("AOT32 symbol-stub report count overflows");
            }
            recordRange(graphConfig, before, AOT32SeedSource::SymbolStub,
                        imageIndex, node.guestPath, provenance);
        }

        if (config.discoverModuleInitializers) {
            const size_t before = graphConfig.staticSeeds.size();
            status = AOT32SeedDiscovery::appendModuleInitializers(
                memory, image, slide, graphConfig.staticSeeds);
            if (!status) return status;
            if (!addSize(graphConfig.staticSeeds.size() - before,
                         moduleInitializerSeedCount)) {
                return invalid("AOT32 initializer report count overflows");
            }
            recordRange(graphConfig, before, AOT32SeedSource::ModuleInitializer,
                        imageIndex, node.guestPath, provenance);
        }

        if (config.discoverObjectiveCIMPs) {
            const size_t before = graphConfig.staticSeeds.size();
            ObjC32MetadataReport imageObjC;
            status = AOT32SeedDiscovery::appendObjectiveCIMPs(
                memory, image, slide, graphConfig.staticSeeds, &imageObjC);
            if (!status) return status;
            if (!addSize(graphConfig.staticSeeds.size() - before,
                         objectiveCIMPSeedCount)) {
                return invalid("AOT32 Objective-C IMP report count overflows");
            }
            recordRange(graphConfig, before, AOT32SeedSource::ObjectiveCIMP,
                        imageIndex, node.guestPath, provenance);
            status = accumulateObjCReport(objcMetadata, imageObjC);
            if (!status) return status;
        }
    }

    uint64_t bindOperationCount = 0U;
    for (const auto& binds : loaded.binds) {
        if (!addU64(binds.regular.bindOperations, bindOperationCount) ||
            !addU64(binds.weak.bindOperations, bindOperationCount) ||
            !addU64(binds.lazy.bindOperations, bindOperationCount)) {
            return invalid("AOT32 dyld bind-operation report count overflows");
        }
    }

    const auto& mainImage = loaded.graph.nodes[loaded.graph.mainNode].image;
    size_t compiledBlockCount = 0U;
    status = linkAndValidate(memory, entry, graphConfig, config.registers,
                             mainImage.architecture,
                             loaded.images[loaded.graph.mainNode].preferredBaseAddress,
                             artifact, compiledBlockCount, &provenance);
    if (!status) return status;

    if (report != nullptr) {
        report->guestEntryPoint = entry.guestPC;
        report->entryMode = entry.mode;
        report->loadedImageCount = loaded.graph.nodes.size();
        report->callerSeedCount = callerSeedCount;
        report->functionStartSeedCount = functionStartSeedCount;
        report->exportSeedCount = exportSeedCount;
        report->symbolStubSeedCount = symbolStubSeedCount;
        report->moduleInitializerSeedCount = moduleInitializerSeedCount;
        report->objectiveCIMPSeedCount = objectiveCIMPSeedCount;
        report->totalStaticSeedCount = graphConfig.staticSeeds.size();
        report->compiledBlockCount = compiledBlockCount;
        report->dyldBindOperationCount = bindOperationCount;
        report->objectiveCMetadata = objcMetadata;
        report->seedProvenance = std::move(provenance);
    }
    return core::Status::ok();
}

core::Status AOT32Compiler::compileImageSetToFile(
    const std::string& mainSourcePath,
    const std::string& mainGuestPath,
    const Dyld32ImageLocator& locator,
    const Dyld32ImageSetConfig& imageSetConfig,
    const std::string& artifactPath,
    const AOT32CompileConfig& config,
    AOT32CompileReport* report) {
    AOT32Artifact artifact;
    auto status = compileImageSet(mainSourcePath, mainGuestPath, locator,
                                  imageSetConfig, config, artifact, report);
    if (!status) return status;
    return AOT32Image::write(artifactPath, artifact);
}

}  // namespace mosaic::legacy32
