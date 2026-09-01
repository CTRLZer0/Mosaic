/*
 * Mosaic — experimental Android native namespace loader.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Materializes validated Android ELF PT_LOAD images, establishes stable
 *         link addresses and applies dependency-scoped AArch64 relocations.
 * Changelog:
 * - 2026-09-01: make constructor failure terminal to prevent duplicate side effects.
 * - 2026-09-01: make loaded images move-only so host-derived loadBias stays valid.
 * - 2026-09-01: retain one-shot constructor initialization state.
 * - 2026-09-01: initial materialize/link namespace contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

#include <mosaic/android/AndroidNativeImage.h>
#include <mosaic/android/AndroidNativeRelocator.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidNativeLibrarySourceView {
    size_t planLibraryIndex = 0;
    std::span<const uint8_t> bytes;
};

struct AndroidNativeLoadedLibrary {
    AndroidNativeLoadedLibrary() = default;
    AndroidNativeLoadedLibrary(const AndroidNativeLoadedLibrary&) = delete;
    AndroidNativeLoadedLibrary& operator=(const AndroidNativeLoadedLibrary&) = delete;
    AndroidNativeLoadedLibrary(AndroidNativeLoadedLibrary&&) noexcept = default;
    AndroidNativeLoadedLibrary& operator=(AndroidNativeLoadedLibrary&&) noexcept = default;

    size_t planLibraryIndex = 0;
    AndroidNativeImageLayout layout;

    /// Immutable original ELF bytes. Dynamic hash/symbol/relocation metadata is
    /// always decoded from this validated file image rather than mutable memory.
    std::vector<uint8_t> sourceBytes;

    /// Contiguous materialization of [layout.imageStart, layout.imageEnd).
    /// Relocations are applied here. This storage is not implicitly executable.
    std::vector<uint8_t> imageBytes;
    uint64_t loadBias = 0;

    AndroidNativeRelocationSet relocations;
    AndroidNativeRelocationReport relocationReport;
    bool relocated = false;
    bool initialized = false;

    /// Once guest constructor execution begins, a call-gate failure is terminal.
    /// Retrying could invoke already-run DT_INIT/DT_INIT_ARRAY functions twice.
    bool initializationFailed = false;
};

struct AndroidNativeLoadedNamespace {
    AndroidNativeLoadedNamespace() = default;
    AndroidNativeLoadedNamespace(const AndroidNativeLoadedNamespace&) = delete;
    AndroidNativeLoadedNamespace& operator=(const AndroidNativeLoadedNamespace&) = delete;
    AndroidNativeLoadedNamespace(AndroidNativeLoadedNamespace&&) noexcept = default;
    AndroidNativeLoadedNamespace& operator=(AndroidNativeLoadedNamespace&&) noexcept = default;

    AndroidNativeLinkPlan plan;

    /// Indexed exactly like plan.libraries.
    std::vector<AndroidNativeLoadedLibrary> libraries;

    bool requiresCopyMapping = false;
    bool requiresPagePermissionEmulation = false;

    /// Builds non-owning resolver views. Valid until source/image storage is
    /// resized or the namespace is destroyed.
    [[nodiscard]] std::vector<AndroidNativeLibraryImageView> symbolViews() const;
};

/// Copies PT_LOAD file bytes into zero-filled contiguous storage according to a
/// previously validated ELF description. Host page constraints are classified
/// by buildAndroidNativeImageLayout; no executable permission is granted here.
core::Status materializeAndroidNativeImage(std::span<const uint8_t> source,
                                           const AndroidElfInfo& elf,
                                           uint64_t hostPageSize,
                                           AndroidNativeLoadedLibrary& out);

/// Links already supplied ELF source images. All images are materialized before
/// the first relocation is applied, which preserves legitimate dependency SCCs.
core::Status linkAndroidNativeImages(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibrarySourceView> sources,
    uint64_t hostPageSize,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeLoadedNamespace& out);

/// Convenience APK path: builds the dependency plan, reads each selected native
/// library through the bounded APK reader, then delegates to linkAndroidNativeImages.
core::Status loadAndroidNativeNamespaceFromApk(
    const std::filesystem::path& apkPath,
    const ApkPackageInfo& package,
    ApkAbi abi,
    uint64_t hostPageSize,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeLoadedNamespace& out);

}  // namespace mosaic::android
