/*
 * Mosaic — bundle-local translated dependency-graph preparation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/TranslatedAOTGraphPreparation.h>

#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>
#include <vector>

#include <mosaic/aot/AOTArtifactPreparation.h>
#include <mosaic/dbt/TranslatedAOTGraphCarrier.h>
#include <mosaic/dbt/TranslatedBridgeTable.h>
#include <mosaic/loader/MachODependencyFingerprint.h>
#include <mosaic/loader/MachODependencyGraph.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::dbt {
namespace {

constexpr const char* kRelativeCarrierPath =
    "Contents/Resources/Mosaic/Translations/x86_64-darwin/graph.aot.dylib";
constexpr const char* kRelativeMetadataPath =
    "Contents/Resources/Mosaic/Translations/x86_64-darwin/graph.aot.dylib.meta";
constexpr uint64_t kMaximumValidationSectionBytes = 256ULL * 1024ULL * 1024ULL;

std::vector<std::string> dependencySearchRoots(
    const std::string& executablePath) {
    const std::filesystem::path executable(executablePath);
    const auto macOSDirectory = executable.parent_path();
    const auto contentsDirectory = macOSDirectory.parent_path();
    std::vector<std::string> roots;
    roots.push_back(macOSDirectory.string());
    roots.push_back((contentsDirectory / "Frameworks").string());
    return roots;
}

const loader::SectionInfo* findSection(const loader::ImageInfo& image,
                                       const char* segmentName,
                                       const char* sectionName) {
    for (const auto& segment : image.segments) {
        if (segment.name != segmentName) continue;
        for (const auto& section : segment.sections) {
            if (section.name == sectionName) return &section;
        }
    }
    return nullptr;
}

bool readSection(const std::filesystem::path& path,
                 const loader::ImageInfo& image,
                 const loader::SectionInfo& section,
                 std::vector<uint8_t>& bytes) {
    bytes.clear();
    if (section.size == 0 || section.size > kMaximumValidationSectionBytes ||
        section.size > std::numeric_limits<size_t>::max() ||
        image.sliceOffset > std::numeric_limits<uint64_t>::max() -
                                section.fileOffset) {
        return false;
    }
    const uint64_t offset = image.sliceOffset + section.fileOffset;
    if (offset > static_cast<uint64_t>(std::numeric_limits<std::streamoff>::max()) ||
        section.size > static_cast<uint64_t>(std::numeric_limits<std::streamsize>::max())) {
        return false;
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return false;
    bytes.resize(static_cast<size_t>(section.size));
    stream.seekg(static_cast<std::streamoff>(offset));
    if (!stream) return false;
    stream.read(reinterpret_cast<char*>(bytes.data()),
                static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(stream);
}

bool validGraphCarrier(const std::filesystem::path& path) {
    loader::ImageInfo image;
    if (!loader::MachOLoader().inspectImage(path.string(), image) ||
        image.architecture != loader::Architecture::Arm64 ||
        image.type != loader::ImageType::DynamicLibrary) {
        return false;
    }

    const auto* code = findSection(image, "__TEXT", "__text");
    const auto* metadata = findSection(image, "__DATA_CONST", "__mosaic_meta");
    const auto* bridges = findSection(image, "__DATA_CONST", "__mosaic_bridges");
    const auto* guest = findSection(image, "__DATA", "__mosaic_guest");
    if (code == nullptr || metadata == nullptr || guest == nullptr ||
        code->size == 0 || guest->size == 0) {
        return false;
    }

    std::vector<uint8_t> metadataBytes;
    if (!readSection(path, image, *metadata, metadataBytes)) return false;
    TranslatedAOTDescription description;
    if (!parseTranslatedAOTMetadata(metadataBytes, description) ||
        description.header.guestISA != static_cast<uint8_t>(GuestISA::X86_64) ||
        description.header.hostISA != static_cast<uint8_t>(HostISA::AArch64) ||
        description.header.binaryFormat !=
            static_cast<uint8_t>(GuestBinaryFormat::MachO64) ||
        description.header.guestABI != static_cast<uint8_t>(GuestABI::DarwinX86_64) ||
        (description.header.flags & kTranslatedAOTFlagLibraryImage) != 0U ||
        description.header.codeSize != code->size ||
        description.header.guestPayloadSize != guest->size) {
        return false;
    }

    if (bridges != nullptr) {
        std::vector<uint8_t> bridgeBytes;
        if (!readSection(path, image, *bridges, bridgeBytes)) return false;
        TranslatedBridgeTableData bridgeTable;
        if (!TranslatedBridgeTable().parse(bridgeBytes, bridgeTable)) return false;
    }
    return true;
}

core::Status dependencyFreshnessToken(const std::string& executablePath,
                                      std::string& token) {
    loader::MachODependencyResolverOptions options;
    options.executablePath = executablePath;
    options.searchRoots = dependencySearchRoots(executablePath);
    loader::MachODependencyGraphResult graph;
    loader::MachODependencyResolver resolver(std::move(options));
    auto status = loader::MachODependencyGraph().build(
        executablePath, resolver, graph);
    if (!status) return status;
    return loader::MachODependencyFingerprint().compute(graph, token);
}

core::Status buildGraphCarrier(const std::string& executablePath,
                               const std::filesystem::path& unpublishedPath,
                               X86AOTDependencyCompileReport& report) {
    const std::filesystem::path staging =
        unpublishedPath.string() + ".graph-stage";
    struct StagingCleanup {
        std::filesystem::path path;
        ~StagingCleanup() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    } cleanup{staging};

    X86AOTDependencyCompileOptions options;
    options.searchRoots = dependencySearchRoots(executablePath);
    X86AOTDependencyCompileResult graph;
    auto status = X86AOTDependencyCompiler().compileUnpublished(
        executablePath, staging.string(), options, graph);
    if (!status) return status;

    TranslatedAOTGraphCarrierResult carrier;
    status = TranslatedAOTGraphCarrierBuilder().build(
        staging.string(), graph.manifest, {}, carrier);
    if (!status) return status;
    if (carrier.carrier.image.bytes.size() >
        static_cast<size_t>(std::numeric_limits<std::streamsize>::max())) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "translated graph carrier exceeds stream size limits");
    }

    std::ofstream stream(unpublishedPath, std::ios::binary | std::ios::trunc);
    if (!stream) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to create translated graph carrier artifact");
    }
    stream.write(reinterpret_cast<const char*>(carrier.carrier.image.bytes.data()),
                 static_cast<std::streamsize>(carrier.carrier.image.bytes.size()));
    if (!stream.flush()) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to write translated graph carrier artifact");
    }
    report = std::move(graph.report);
    return core::Status::ok();
}

}  // namespace

core::Status TranslatedAOTGraphPreparationService::ensureForBundle(
    const std::string& bundlePath,
    TranslatedAOTGraphPreparationResult& result) const {
    result = {};
    X86AOTDependencyCompileReport generatedReport;

    aot::AOTArtifactPreparationSpec spec;
    spec.relativeImagePath = kRelativeCarrierPath;
    spec.relativeMetadataPath = kRelativeMetadataPath;
    spec.formatVersion = kTranslatedAOTGraphCacheVersion;
    spec.validateArtifact = validGraphCarrier;
    spec.freshnessProvider = dependencyFreshnessToken;
    spec.buildArtifact = [&generatedReport](
        const std::string& executablePath,
        const std::filesystem::path& unpublishedPath) {
        return buildGraphCarrier(executablePath, unpublishedPath, generatedReport);
    };

    aot::AOTArtifactPreparationResult prepared;
    const auto status = aot::AOTArtifactPreparationService().ensureForBundle(
        bundlePath, spec, prepared);
    result.carrierPath = prepared.imagePath;
    result.generated = prepared.generated;
    if (prepared.generated) result.compileReport = std::move(generatedReport);
    return status;
}

}  // namespace mosaic::dbt
