/*
 * Mosaic — x86-64 Ahead-of-Time compiler frontend.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/dbt/X86AOTCompiler.h>

#include <chrono>
#include <filesystem>
#include <limits>
#include <set>
#include <vector>

#include <mosaic/dbt/TranslatedAOT.h>
#include <mosaic/dbt/TranslationEngine.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>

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

bool executableSliceFor(const loader::MappedImage& image, uint64_t pc,
                        ExecutableSlice& out) {
    for (const auto& segment : image.info().segments) {
        if (segment.virtualSize == 0 || segment.name == "__PAGEZERO" ||
            (segment.initialProtection & 0x4) == 0 || pc < segment.virtualAddress ||
            pc - segment.virtualAddress >= segment.virtualSize) {
            continue;
        }
        const uint64_t remaining = segment.virtualSize - (pc - segment.virtualAddress);
        const auto offset = image.offsetForVMAddress(pc, 1);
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

}  // namespace

core::Status X86AOTCompiler::compileMachO(const std::string& executablePath,
                                          const std::string& outputPath,
                                          X86AOTCompileReport& report) const {
    loader::MachOLoader loader;
    loader::MappedImage image;
    auto status = loader.materializeImage(executablePath, 0, image);
    if (!status) return status;
    if (image.info().architecture != loader::Architecture::X86_64) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "x86 AOT compiler requires an x86_64 Mach-O image");
    }
    if (!image.entryPointAddress().has_value()) {
        return invalid("x86_64 Mach-O image has no executable entry point");
    }

    const TranslationProfile profile = TranslationProfile::darwinX86_64ToAArch64();
    TranslationEngine engine(profile);
    std::set<uint64_t> pending;
    std::set<uint64_t> translatedPCs;
    pending.insert(*image.entryPointAddress());

    // Exported code provides safe extra seeds for callbacks/function pointers
    // that are not reachable through a direct edge from LC_MAIN.
    for (const auto& symbol : image.info().exports) {
        if (symbol.isReexport() || symbol.isAbsolute() ||
            symbol.imageOffset > std::numeric_limits<uint64_t>::max() -
                                     image.preferredBaseAddress()) {
            continue;
        }
        const uint64_t address = image.preferredBaseAddress() + symbol.imageOffset;
        addBlockTarget(image, address, pending);
    }

    std::vector<TranslatedBlock> blocks;
    blocks.reserve(256);
    X86AOTCompileReport result;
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
        if (!status) return status;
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
        switch (block.exitKind) {
            case BlockExitKind::Fallthrough:
            case BlockExitKind::DirectJump:
            case BlockExitKind::Syscall:
                queueTarget(block.exitTarget);
                break;
            case BlockExitKind::DirectCall:
                queueTarget(block.exitTarget);
                if (block.guestPC <= std::numeric_limits<uint64_t>::max() -
                                         block.guestSize) {
                    queueTarget(block.guestPC + block.guestSize);
                } else {
                    return invalid("x86 call fallthrough address overflows");
                }
                break;
            case BlockExitKind::Return:
                break;
        }
        blocks.push_back(std::move(block));
    }

    if (blocks.empty()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "x86 AOT compiler found no translatable code");
    }

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path finalPath(outputPath);
    const std::filesystem::path temporaryPath =
        outputPath + "." + std::to_string(static_cast<long long>(nonce)) + ".tmp";
    std::error_code error;
    if (!finalPath.parent_path().empty()) {
        std::filesystem::create_directories(finalPath.parent_path(), error);
        if (error) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "unable to create translated AOT directory");
        }
    }

    TranslatedAOTImage artifact;
    status = artifact.write(temporaryPath.string(), profile, image, blocks);
    if (!status) {
        std::filesystem::remove(temporaryPath, error);
        return status;
    }
    TranslatedAOTDescription validation;
    status = artifact.describe(temporaryPath.string(), validation);
    if (!status) {
        std::filesystem::remove(temporaryPath, error);
        return status;
    }
    std::filesystem::rename(temporaryPath, finalPath, error);
    if (error) {
        std::filesystem::remove(temporaryPath, error);
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to publish translated AOT image atomically");
    }

    result.translatedBlocks = blocks.size();
    report = result;
    return core::Status::ok();
}

}  // namespace mosaic::dbt
