/*
 * Mosaic — updateable runtime/toolchain package contract.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Versioned package metadata used to install runtimes, compilers,
 *         package managers, SDKs and native tools without hard-coded versions.
 * Changelog:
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
    RuntimePackageKind kind = RuntimePackageKind::Custom;
    RuntimePackageCategory category = RuntimePackageCategory::Runtime;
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

/// Parses Mosaic's canonical line-oriented package manifest. Optional policy
/// fields are backwards-compatible: older runtime manifests remain valid.
core::Status parseRuntimePackageManifest(std::string_view text,
                                         RuntimePackageManifest& out);

/// Serializes a validated manifest to Mosaic's canonical stable form. Stores
/// persist this exact metadata beside each installed version so ACTIVE package
/// discovery survives process/app restarts without consulting the network.
core::Status serializeRuntimePackageManifest(const RuntimePackageManifest& manifest,
                                              std::string& out);

/// Strict numeric dotted-version comparison. Pre-release suffixes sort below
/// the corresponding stable release. Returns -1, 0 or 1.
int compareRuntimeVersions(std::string_view lhs, std::string_view rhs);

std::optional<RuntimePackageArtifact> selectRuntimeArtifact(
    const RuntimePackageManifest& manifest,
    std::string_view platform,
    std::string_view architecture);

/// Validates identifiers, dependency IDs, hashes, relative entry paths and ABI
/// compatibility before an installer is allowed to stage executable content.
core::Status validateRuntimePackageManifest(const RuntimePackageManifest& manifest,
                                             uint32_t mosaicABI = 1);

}  // namespace mosaic::runtime
