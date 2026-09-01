/*
 * Mosaic — experimental Android native symbol namespace.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded ELF GNU/SysV hash lookup plus dependency-scoped Android
 *         symbol resolution for APK libraries and Mosaic-owned platform ABIs.
 * Changelog:
 * - 2026-09-01: initial packaged/platform symbol namespace contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/android/AndroidNativeLinker.h>
#include <mosaic/android/AndroidRelocations.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

enum class AndroidNativeSymbolOrigin : uint8_t {
    Packaged,
    Platform,
};

struct AndroidNativeLibraryImageView {
    /// Index into AndroidNativeLinkPlan::libraries.
    size_t planLibraryIndex = 0;
    std::span<const uint8_t> bytes;

    /// Native load bias: host image address corresponding to guest VA zero.
    uint64_t loadBias = 0;
};

struct AndroidNativeLookupScope {
    /// Consumer first, followed by packaged DT_NEEDED dependencies in stable
    /// breadth-first order. Libraries outside this graph are deliberately absent.
    std::vector<size_t> packagedLibraryIndices;

    /// Platform DT_NEEDED names encountered while traversing the same graph.
    std::vector<std::string> platformLibraries;
};

struct AndroidNativeResolvedSymbol {
    bool found = false;
    AndroidNativeSymbolOrigin origin = AndroidNativeSymbolOrigin::Packaged;
    size_t planLibraryIndex = 0;
    std::string library;
    AndroidElfDynamicSymbol symbol;
    uint64_t address = 0;
};

/// Abstract platform ABI boundary. Implementations must return only addresses
/// intentionally exported to Android guests; host-global dlsym is not a valid
/// implementation of this interface.
class AndroidNativePlatformSymbolResolver {
public:
    virtual ~AndroidNativePlatformSymbolResolver() = default;

    virtual void* resolve(std::string_view soname,
                          std::string_view symbol) const noexcept = 0;
};

/// Resolver for the platform ABIs already owned by Mosaic (currently the
/// libandroid/native-window surface subset and provider-routed EGL/GLES/Vulkan).
class MosaicAndroidPlatformSymbolResolver final
    : public AndroidNativePlatformSymbolResolver {
public:
    void* resolve(std::string_view soname,
                  std::string_view symbol) const noexcept override;
};

/// Builds the lookup scope for one packaged consumer without exposing unrelated
/// APK libraries. Packaged dependencies preserve DT_NEEDED order; duplicate
/// edges and platform identities are collapsed on first encounter.
core::Status buildAndroidNativeLookupScope(const AndroidNativeLinkPlan& plan,
                                           size_t consumerLibraryIndex,
                                           AndroidNativeLookupScope& out);

/// Looks up one exported dynamic symbol in a validated ELF image using DT_GNU_HASH
/// when available, otherwise DT_HASH. No unbounded dynsym scan is performed.
/// NotFound means the image legitimately does not export `name`.
core::Status lookupAndroidElfExport(std::span<const uint8_t> bytes,
                                    const AndroidElfInfo& elf,
                                    std::string_view name,
                                    AndroidElfDynamicSymbol& out);

/// Resolves one name in the consumer's Android dependency scope. Packaged images
/// are searched before Mosaic platform libraries, and only declared dependencies
/// participate. Returned addresses are native addresses (`loadBias + st_value`).
core::Status resolveAndroidNativeSymbol(
    const AndroidNativeLinkPlan& plan,
    std::span<const AndroidNativeLibraryImageView> images,
    size_t consumerLibraryIndex,
    std::string_view name,
    const AndroidNativePlatformSymbolResolver* platformResolver,
    AndroidNativeResolvedSymbol& out);

}  // namespace mosaic::android
