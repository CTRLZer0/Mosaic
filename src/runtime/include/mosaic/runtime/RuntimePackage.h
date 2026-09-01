/*
 * Mosaic — updateable runtime/toolchain package contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Versioned package metadata used to install runtimes, compilers,
 *         package managers, SDKs, native tools and compatibility data.
 * Changelog:
 * - 2026-08-29: distinguish executable providers from compatibility-pack payloads.
 * - 2026-08-29: add catalog display name/summary metadata.
 * - 2026-08-29: add audience metadata for profile-aware onboarding.
 * - 2026-08-29: advance Mosaic package ABI to v2 for provider command broker support.
 * - 2026-08-29: generalize packages with category, dependencies and install policy.
 * - 2026-08-29: persist canonical package manifests for restart-safe activation.
 * - 2026-08-29: initial package/update contract.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/process/RuntimeAdapter.h>

namespace mosaic::runtime {

inline constexpr uint32_t kMosaicRuntimePackageABI = 2;

enum class RuntimePackageKind : uint8_t {
    NodeJS,
    Python,
    Bun,
    Curl,
    Clang,
    Rustup,
    GenericTool,
    Custom,
};

enum class RuntimePackageCategory : uint8_t {
    Runtime,
    Compiler,
    Toolchain,
    PackageManager,
    Utility,
    SDK,
};

/// Describes what an artifact contributes after the common download, hash,
/// staging, activation and rollback pipeline has accepted it.
///
/// NativeProvider preserves the existing executable runtime/toolchain path.
/// CompatibilityPack is immutable Mosaic data and is validated by the
/// compatibility engine instead of being patched/signed as Mach-O code.
enum class RuntimePackagePayload : uint8_t {
    NativeProvider,
    CompatibilityPack,
};

/// Used only for discovery/recommendation. It never changes permissions or
/// prevents a package from being installed manually from Toolchains settings.
enum class RuntimePackageAudience : uint8_t { All, Developer, EndUser };

enum class RuntimeUpdateChannel : uint8_t { Stable, LTS, Preview };

struct RuntimePackageArtifact {
    std::string platform;
    std::string architecture;
    std::string url;
    std::string sha256;
    std::string entryLibrary;
    std::string providerSymbol = "mosaic_runtime_provider_v1";
    uint64_t size = 0;
};

struct RuntimePackageManifest {
    uint32_t schemaVersion = 1;
    std::string packageID;
    std::string displayName;
    std::string summary;
    RuntimePackageKind kind = RuntimePackageKind::Custom;
    RuntimePackageCategory category = RuntimePackageCategory::Runtime;
    RuntimePackagePayload payload = RuntimePackagePayload::NativeProvider;
    RuntimePackageAudience audience = RuntimePackageAudience::All;
    RuntimeUpdateChannel channel = RuntimeUpdateChannel::Stable;
    std::string version;
    uint32_t providerABIVersion = 1;
    uint32_t minimumMosaicABI = 1;
    bool bootstrapRequired = false;
    bool autoUpdate = false;
    std::vector<std::string> dependencies;
    std::vector<std::string> commands;
    std::vector<RuntimePackageArtifact> artifacts;
};

core::Status parseRuntimePackageManifest(std::string_view text,
                                         RuntimePackageManifest& out);
core::Status serializeRuntimePackageManifest(const RuntimePackageManifest& manifest,
                                              std::string& out);
int compareRuntimeVersions(std::string_view lhs, std::string_view rhs);
std::optional<RuntimePackageArtifact> selectRuntimeArtifact(
    const RuntimePackageManifest& manifest,
    std::string_view platform,
    std::string_view architecture);
core::Status validateRuntimePackageManifest(
    const RuntimePackageManifest& manifest,
    uint32_t mosaicABI = kMosaicRuntimePackageABI);

}  // namespace mosaic::runtime
