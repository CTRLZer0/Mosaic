/*
 * Mosaic — experimental Android native namespace loader.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Materializes validated AArch64 ELF images and applies relocations only
 *         after the complete dependency namespace has stable link addresses.
 * Changelog:
 * - 2026-09-01: initial materialize/link namespace implementation.
 */
#include <mosaic/android/AndroidNativeLoader.h>

#include <mosaic/android/AndroidElf.h>
#include <mosaic/android/ApkPackage.h>

#include <cstring>
#include <limits>
#include <new>
#include <utility>

namespace mosaic::android {
namespace {

constexpr size_t kMaximumNativeSourceBytes = 128u * 1024u * 1024u;
constexpr uint64_t kMaximumMaterializedImageBytes = 512ull * 1024ull * 1024ull;
constexpr uint64_t kMaximumNamespaceImageBytes = 1024ull * 1024ull * 1024ull;

bool addWouldOverflow(uint64_t lhs, uint64_t rhs) {
    return rhs > std::numeric_limits<uint64_t>::max() - lhs;
}

bool rangeWithin(uint64_t offset, uint64_t length, uint64_t total) {
    return offset <= total && length <= total - offset;
}

core::Status validateSourceIdentity(const AndroidNativeLibraryPlan& planned,
                                    const AndroidElfInfo& inspected) {
    if (planned.elf.soname != inspected.soname ||
        planned.elf.neededLibraries != inspected.neededLibraries) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android native source changed after dependency planning");
    }
    return core::Status::ok();
}

}  // namespace

std::vector<AndroidNativeLibraryImageView> AndroidNativeLoadedNamespace::symbolViews() const {
    std::vector<AndroidNativeLibraryImageView> views;
    views.reserve(libraries.size());
    for (const auto& library : libraries) {
        views.push_back(AndroidNativeLibraryImageView{
            library.planLibraryIndex,
            library.sourceBytes,
            library.loadBias,
        });
    }
    return views;
}

core::Status materializeAndroidNativeImage(std::span<const uint8_t> source,
                                           const AndroidElfInfo& elf,
                                           uint64_t hostPageSize,
                                           AndroidNativeLoadedLibrary& out) {
    out = {};
    if (source.empty() || source.size() > kMaximumNativeSourceBytes) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Android native source image is empty or exceeds loader limit");
    }

    auto status = buildAndroidNativeImageLayout(elf, hostPageSize, out.layout);
    if (!status) return status;
    if (out.layout.imageSize == 0 ||
        out.layout.imageSize > kMaximumMaterializedImageBytes ||
        out.layout.imageSize > std::numeric_limits<size_t>::max()) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Android native materialized image exceeds loader limit");
    }

    try {
        out.sourceBytes.assign(source.begin(), source.end());
        out.imageBytes.assign(static_cast<size_t>(out.layout.imageSize), 0);
    } catch (const std::bad_alloc&) {
        out = {};
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Android native image allocation failed");
    }

    for (const auto& segment : elf.loadSegments) {
        if (!rangeWithin(segment.fileOffset, segment.fileSize, source.size()) ||
            segment.virtualAddress < out.layout.imageStart) {
            out = {};
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android PT_LOAD source range is inconsistent during materialization");
        }
        const uint64_t destinationOffset = segment.virtualAddress - out.layout.imageStart;
        if (!rangeWithin(destinationOffset, segment.memorySize, out.imageBytes.size()) ||
            segment.fileSize > segment.memorySize) {
            out = {};
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Android PT_LOAD destination range is inconsistent during materialization");
        }
        if (segment.fileSize != 0) {
            std::memcpy(out.imageBytes.data() + static_cast<size_t>(destinationOffset),
                        source.data() + static_cast<size_t>(segment.fileOffset),
                        static_cast<size_t>(segment.fileSize));
        }
        // imageBytes starts zero-filled, so p_memsz - p_filesz is BSS without a
        // second memset and remains deterministic across overlapping page plans.
    }

    const uint64_t hostImageStart = static_cast<uint64_t>(
        reinterpret_cast<uintptr_t>(out.imageBytes.data()));
    if (hostImageStart < out.layout.imageStart) {
        out = {};
        return core::Status::error(core::StatusCode::Unsupported,
                                   "Android guest virtual base cannot be represented by host materialized image");
    }
    out.loadBias = hostImageStart - out.layout.imageStart;

    status = decodeAndroidNativeRelocations(out.sourceBytes, elf, out.relocations);
    if (!status) {
        out = {};
        return status;
    }
    return core::Status::ok();
}

core::Status linkAndroidNativeImages(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibrarySourceView> sources,
    uint64_t hostPageSize,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeLoadedNamespace& out) {
    out = {};
    if (!plan.readyToLoad()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android native link plan is empty or has unresolved dependencies");
    }
    if (sources.size() != plan.libraries.size()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Android native source count does not match link plan");
    }

    std::vector<const AndroidNativeLibrarySourceView*> sourceByPlanIndex(
        plan.libraries.size(), nullptr);
    for (const auto& source : sources) {
        if (source.planLibraryIndex >= plan.libraries.size()) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "Android native source references invalid plan index");
        }
        if (sourceByPlanIndex[source.planLibraryIndex] != nullptr) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Android native source duplicates one plan library");
        }
        sourceByPlanIndex[source.planLibraryIndex] = &source;
    }

    out.plan = plan;
    out.libraries.resize(plan.libraries.size());
    uint64_t aggregateImageBytes = 0;
    for (size_t index = 0; index < plan.libraries.size(); ++index) {
        const auto* source = sourceByPlanIndex[index];
        if (source == nullptr) {
            out = {};
            return core::Status::error(core::StatusCode::NotFound,
                                       "Android native source is missing for planned library");
        }

        AndroidElfInfo inspected;
        auto status = inspectAndroidElf(source->bytes, inspected);
        if (!status) {
            out = {};
            return status;
        }
        status = validateSourceIdentity(plan.libraries[index], inspected);
        if (!status) {
            out = {};
            return status;
        }
        out.plan.libraries[index].elf = inspected;

        status = materializeAndroidNativeImage(source->bytes, inspected,
                                               hostPageSize, out.libraries[index]);
        if (!status) {
            out = {};
            return status;
        }
        out.libraries[index].planLibraryIndex = index;
        if (addWouldOverflow(aggregateImageBytes, out.libraries[index].layout.imageSize) ||
            aggregateImageBytes + out.libraries[index].layout.imageSize >
                kMaximumNamespaceImageBytes) {
            out = {};
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "Android native namespace exceeds materialized image limit");
        }
        aggregateImageBytes += out.libraries[index].layout.imageSize;
        out.requiresCopyMapping = out.requiresCopyMapping ||
            out.libraries[index].layout.requiresCopyMapping;
        out.requiresPagePermissionEmulation = out.requiresPagePermissionEmulation ||
            out.libraries[index].layout.requiresPagePermissionEmulation;
    }

    if (out.plan.loadGroups.empty()) {
        out = {};
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android native link plan contains no load groups");
    }

    const auto resolverViews = out.symbolViews();
    std::vector<bool> relocated(out.libraries.size(), false);
    for (const auto& group : out.plan.loadGroups) {
        if (group.libraryIndices.empty()) {
            out = {};
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Android native link plan contains an empty load group");
        }
        for (const size_t libraryIndex : group.libraryIndices) {
            if (libraryIndex >= out.libraries.size() || relocated[libraryIndex]) {
                out = {};
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "Android native load group references invalid or duplicate library");
            }
            auto& library = out.libraries[libraryIndex];
            AndroidNativeWritableImageView writable;
            writable.planLibraryIndex = libraryIndex;
            writable.memory = library.imageBytes;
            writable.imageVirtualStart = library.layout.imageStart;
            writable.loadBias = library.loadBias;

            auto status = applyAndroidNativeRelocations(
                out.plan, resolverViews, writable, library.relocations,
                platformResolver, library.relocationReport);
            if (!status) {
                out = {};
                return status;
            }
            library.relocated = true;
            relocated[libraryIndex] = true;
        }
    }

    for (const bool done : relocated) {
        if (!done) {
            out = {};
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Android native link plan omitted a library from relocation order");
        }
    }
    return core::Status::ok();
}

core::Status loadAndroidNativeNamespaceFromApk(
    const std::filesystem::path& apkPath,
    const ApkPackageInfo& package,
    ApkAbi abi,
    uint64_t hostPageSize,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeLoadedNamespace& out) {
    out = {};
    AndroidNativeLinkPlan plan;
    auto status = buildAndroidNativeLinkPlan(apkPath, package, abi, plan);
    if (!status) return status;
    if (!plan.readyToLoad()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android APK native namespace has unresolved dependencies");
    }

    std::vector<std::vector<uint8_t>> ownedSources(plan.libraries.size());
    std::vector<AndroidNativeLibrarySourceView> sourceViews;
    sourceViews.reserve(plan.libraries.size());
    for (size_t index = 0; index < plan.libraries.size(); ++index) {
        const size_t packageIndex = plan.libraries[index].packageLibraryIndex;
        if (packageIndex >= package.nativeLibraries.size()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Android native plan references invalid APK library index");
        }
        status = readApkEntry(apkPath, package.nativeLibraries[packageIndex].path,
                              kMaximumNativeSourceBytes, ownedSources[index]);
        if (!status) return status;
        sourceViews.push_back(AndroidNativeLibrarySourceView{index, ownedSources[index]});
    }

    return linkAndroidNativeImages(plan, sourceViews, hostPageSize,
                                   platformResolver, out);
}

}  // namespace mosaic::android
