/*
 * Mosaic — x86-64 Ahead-of-Time compiler frontend.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/X86AOTCompiler.h>

#include <algorithm>
#include <limits>
#include <set>
#include <utility>
#include <vector>

#include <mosaic/core/AtomicFile.h>
#include <mosaic/dbt/TranslationEngine.h>
#include <mosaic/loader/MachOLoader.h>

namespace mosaic::dbt {
namespace {

constexpr size_t kMaximumTranslatedBlocks = 100000;

core::Status invalid(std::string message) {
    return core::Status::error(core::StatusCode::InvalidFormat, std::move(message));
}

struct ExecutableSlice {
    size_t offset = 0;
    size_t size = 0;
};

bool executableSliceFor(const loader::MappedImage& image, uint64_t runtimePC,
                        ExecutableSlice& out) {
    const uint64_t slide = image.slide();
    for (const auto& segment : image.info().segments) {
        if (segment.virtualSize == 0 || segment.name == "__PAGEZERO" ||
            (segment.initialProtection & 0x4) == 0 ||
            segment.virtualAddress > std::numeric_limits<uint64_t>::max() - slide) {
            continue;
        }
        const uint64_t runtimeBase = segment.virtualAddress + slide;
        if (runtimePC < runtimeBase || runtimePC - runtimeBase >= segment.virtualSize) {
            continue;
        }
        const uint64_t remaining = segment.virtualSize - (runtimePC - runtimeBase);
        const auto offset = image.offsetForRuntimeAddress(runtimePC, 1);
        if (!offset.has_value() || *offset >= image.bytes().size()) return false;
        const uint64_t available = image.bytes().size() - *offset;
        const uint64_t bounded = std::min(remaining, available);
        if (bounded == 0 || bounded > std::numeric_limits<size_t>::max()) return false;
        out = {*offset, static_cast<size_t>(bounded)};
        return true;
    }
    return false;
}

bool addBlockTarget(const loader::MappedImage& image, uint64_t target,
                    std::set<uint64_t>& pending) {
    ExecutableSlice slice;
    if (!executableSliceFor(image, target, slice)) return false;
    pending.insert(target);
    return true;
}

core::Status validateRole(const loader::MappedImage& image,
                          TranslatedAOTImageRole role) {
    if (role == TranslatedAOTImageRole::Executable) {
        if (image.info().type != loader::ImageType::Executable) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "x86 AOT executable role requires MH_EXECUTE");
        }
        if (!image.entryPointAddress().has_value()) {
            return invalid("x86_64 executable Mach-O image has no entry point");
        }
        return core::Status::ok();
    }
    if (image.info().type != loader::ImageType::DynamicLibrary &&
        image.info().type != loader::ImageType::Bundle) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "x86 AOT library role requires MH_DYLIB or MH_BUNDLE");
    }
    return core::Status::ok();
}

}  // namespace

core::Status X86AOTCompiler::compileMachO(const std::string& executablePath,
                                          const std::string& outputPath,
                                          X86AOTCompileReport& report) const {
    core::AtomicFilePublisher publisher;
    auto status = core::AtomicFilePublisher::prepare(outputPath, publisher);
    if (!status) return status;

    X86AOTCompileReport generated;
    status = compileMachOUnpublished(executablePath,
                                     publisher.temporaryPath().string(),
                                     generated);
    if (!status) {
        report = generated;
        return status;
    }
    status = publisher.commit();
    if (!status) return status;

    report = generated;
    return core::Status::ok();
}

core::Status X86AOTCompiler::compileMachOUnpublished(
    const std::string& executablePath,
    const std::string& unpublishedPath,
    X86AOTCompileReport& report) const {
    return compileMachOImageUnpublished(executablePath, unpublishedPath,
                                        TranslatedAOTImageRole::Executable,
                                        0, report);
}

core::Status X86AOTCompiler::compileMachOImageUnpublished(
    const std::string& imagePath,
    const std::string& unpublishedPath,
    TranslatedAOTImageRole role,
    X86AOTCompileReport& report) const {
    return compileMachOImageUnpublished(imagePath, unpublishedPath, role, 0, report);
}

core::Status X86AOTCompiler::compileMachOImageUnpublished(
    const std::string& imagePath,
    const std::string& unpublishedPath,
    TranslatedAOTImageRole role,
    uint64_t guestLoadAddress,
    X86AOTCompileReport& report) const {
    loader::MappedImage image;
    auto status = loader::MachOLoader().materializeImage(imagePath, guestLoadAddress, image);
    if (!status) return status;
    return compileMappedImageUnpublished(image, unpublishedPath, role, report);
}

core::Status X86AOTCompiler::compileMappedImageUnpublished(
    const loader::MappedImage& image,
    const std::string& unpublishedPath,
    TranslatedAOTImageRole role,
    X86AOTCompileReport& report) const {
    std::vector<loader::MachOCodeSeed> staticSeeds;
    loader::MachOCodeDiscoveryReport discoveryReport;
    auto status = loader::MachOCodeDiscovery().discover(image, staticSeeds,
                                                        &discoveryReport);
    if (!status) return status;
    return compileMappedImageUnpublished(image, staticSeeds, discoveryReport,
                                         unpublishedPath, role, report);
}

core::Status X86AOTCompiler::compileMappedImageUnpublished(
    const loader::MappedImage& image,
    const std::vector<loader::MachOCodeSeed>& staticSeeds,
    const loader::MachOCodeDiscoveryReport& discoveryReport,
    const std::string& unpublishedPath,
    TranslatedAOTImageRole role,
    X86AOTCompileReport& report) const {
    report = {};
    if (image.info().architecture != loader::Architecture::X86_64) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "x86 AOT compiler requires an x86_64 Mach-O image");
    }
    auto status = validateRole(image, role);
    if (!status) return status;
    if (staticSeeds.empty()) {
        return invalid("Mach-O static code discovery produced no executable AOT seeds");
    }

    X86AOTCompileReport result;
    result.staticSeedCount = staticSeeds.size();
    result.functionStartSeedCount = discoveryReport.functionStartSeeds;
    result.initializerSeedCount = discoveryReport.initializerPointerSeeds +
                                  discoveryReport.initializerOffsetSeeds;
    result.fixupRebaseSeedCount = discoveryReport.fixupRebaseSeeds;
    result.rejectedStaticSeeds = discoveryReport.rejectedCandidates;

    const TranslationProfile profile = TranslationProfile::darwinX86_64ToAArch64();
    TranslationEngine engine(profile);
    std::set<uint64_t> pending;
    std::set<uint64_t> translatedPCs;
    for (const auto& seed : staticSeeds) {
        const auto runtimeSeed = image.runtimeAddressForVMAddress(seed.address);
        if (!runtimeSeed.has_value() || !addBlockTarget(image, *runtimeSeed, pending)) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Mach-O AOT discovery returned a non-executable seed");
        }
    }

    std::vector<TranslatedBlock> blocks;
    blocks.reserve(std::min<size_t>(staticSeeds.size() * 2U, 4096U));
    while (!pending.empty()) {
        if (blocks.size() >= kMaximumTranslatedBlocks) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "x86 AOT block graph exceeds safety limit");
        }
        const uint64_t pc = *pending.begin();
        pending.erase(pending.begin());
        if (!translatedPCs.insert(pc).second) continue;

        ExecutableSlice slice;
        if (!executableSliceFor(image, pc, slice)) {
            ++result.unresolvedDirectTargets;
            continue;
        }
        const auto bytes = image.bytes().subspan(slice.offset, slice.size);
        TranslatedBlock block;
        status = engine.translateBlock(bytes, pc, block);
        if (!status) {
            report = result;
            return status;
        }
        if (block.guestSize == 0 || block.hostWords.empty()) {
            return invalid("x86 translator produced an empty block");
        }
        result.translatedGuestBytes += block.guestSize;
        result.emittedHostBytes += block.hostWords.size() * sizeof(uint32_t);

        const auto queueTarget = [&](uint64_t target) {
            if (!addBlockTarget(image, target, pending)) {
                ++result.unresolvedDirectTargets;
            }
        };
        const auto queueKnownFallthrough = [&] {
            if (block.guestPC <= std::numeric_limits<uint64_t>::max() -
                                     block.guestSize) {
                queueTarget(block.guestPC + block.guestSize);
                return core::Status::ok();
            }
            return invalid("x86 block fallthrough address overflows");
        };
        switch (block.exitKind) {
            case BlockExitKind::Fallthrough:
            case BlockExitKind::DirectJump:
            case BlockExitKind::Syscall:
                queueTarget(block.exitTarget);
                break;
            case BlockExitKind::DirectCall:
                queueTarget(block.exitTarget);
                status = queueKnownFallthrough();
                if (!status) return status;
                break;
            case BlockExitKind::IndirectCall:
                status = queueKnownFallthrough();
                if (!status) return status;
                break;
            case BlockExitKind::ConditionalJump:
                queueTarget(block.exitTarget);
                status = queueKnownFallthrough();
                if (!status) return status;
                break;
            case BlockExitKind::IndirectJump:
            case BlockExitKind::Return:
                break;
        }
        blocks.push_back(std::move(block));
    }

    result.translatedBlocks = blocks.size();
    report = result;
    if (blocks.empty()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "x86 AOT compiler found no translatable code");
    }
    if (result.unresolvedDirectTargets != 0) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "x86 AOT direct control-flow closure is incomplete (" +
                std::to_string(result.unresolvedDirectTargets) +
                " unresolved target(s)); runtime translation is disabled");
    }

    TranslatedAOTImage artifact;
    status = artifact.write(unpublishedPath, profile, image, blocks, role);
    if (!status) return status;
    TranslatedAOTDescription validation;
    status = artifact.describe(unpublishedPath, validation);
    if (!status) return status;

    return core::Status::ok();
}

}  // namespace mosaic::dbt
