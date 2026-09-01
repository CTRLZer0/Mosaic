/*
 * Mosaic — experimental Android native namespace loader.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Materializes validated Android ELF PT_LOAD images, establishes stable
 *         link addresses and applies dependency-scoped AArch64 relocations.
 * Changelog:
 * - 2026-09-01: expose bounded runtime-address helpers for JNI/constructors.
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
#include <string>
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
    std::vector<uint8_t> sourceBytes;
    std::vector<uint8_t> imageBytes;
    uint64_t loadBias = 0;
    AndroidNativeRelocationSet relocations;
    AndroidNativeRelocationReport relocationReport;
    bool relocated = false;
    bool initialized = false;
    bool initializationFailed = false;
};

struct AndroidNativeLoadedNamespace {
    AndroidNativeLoadedNamespace() = default;
    AndroidNativeLoadedNamespace(const AndroidNativeLoadedNamespace&) = delete;
    AndroidNativeLoadedNamespace& operator=(const AndroidNativeLoadedNamespace&) = delete;
    AndroidNativeLoadedNamespace(AndroidNativeLoadedNamespace&&) noexcept = default;
    AndroidNativeLoadedNamespace& operator=(AndroidNativeLoadedNamespace&&) noexcept = default;

    AndroidNativeLinkPlan plan;
    std::vector<AndroidNativeLoadedLibrary> libraries;
    bool requiresCopyMapping = false;
    bool requiresPagePermissionEmulation = false;

    [[nodiscard]] std::vector<AndroidNativeLibraryImageView> symbolViews() const;
};

/// Finds a runtime-address range inside one materialized guest image. The returned
/// span never escapes imageBytes and therefore remains valid until the namespace is moved/destroyed.
core::Status androidNativeRuntimeMemory(
    AndroidNativeLoadedNamespace& loaded,
    uint64_t runtimeAddress,
    size_t size,
    std::span<uint8_t>& out);

core::Status androidNativeRuntimeMemory(
    const AndroidNativeLoadedNamespace& loaded,
    uint64_t runtimeAddress,
    size_t size,
    std::span<const uint8_t>& out);

/// Reads a NUL-terminated string only from materialized guest memory. The maximum
/// includes the terminator search bound; no direct guest pointer dereference occurs.
core::Status readAndroidNativeCString(
    const AndroidNativeLoadedNamespace& loaded,
    uint64_t runtimeAddress,
    size_t maximumBytes,
    std::string& out);

/// True only when the runtime address belongs to an executable PT_LOAD range of
/// one library in the loaded namespace.
bool androidNativeRuntimeAddressExecutable(
    const AndroidNativeLoadedNamespace& loaded,
    uint64_t runtimeAddress) noexcept;

core::Status materializeAndroidNativeImage(std::span<const uint8_t> source,
                                           const AndroidElfInfo& elf,
                                           uint64_t hostPageSize,
                                           AndroidNativeLoadedLibrary& out);

core::Status linkAndroidNativeImages(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibrarySourceView> sources,
    uint64_t hostPageSize,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeLoadedNamespace& out);

core::Status loadAndroidNativeNamespaceFromApk(
    const std::filesystem::path& apkPath,
    const ApkPackageInfo& package,
    ApkAbi abi,
    uint64_t hostPageSize,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeLoadedNamespace& out);

}  // namespace mosaic::android
