/*
 * Mosaic — active runtime bootstrap implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: ACTIVE package discovery, platform selection and adapter registration.
 * Changelog:
 * - 2026-09-06: load signed bundled bootstrap providers missing from the ACTIVE store.
 * - 2026-08-29: ignore data-only compatibility packages in the executable provider bootstrap.
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/runtime/RuntimeBootstrap.h>

#include <mosaic/runtime/DynamicRuntimeAdapter.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

namespace mosaic::runtime {
namespace {

bool bundledBootstrapProvider(std::string_view packageID,
                              RuntimePackageManifest& manifest,
                              std::filesystem::path& packageRoot) {
    const char* rawRoot = std::getenv("MOSAIC_RUNTIME_PROVIDER_BUNDLE_ROOT");
    if (rawRoot == nullptr || rawRoot[0] == '\0') return false;
    std::error_code ec;
    packageRoot = std::filesystem::weakly_canonical(
        std::filesystem::path(rawRoot) / std::string(packageID), ec);
    if (ec || !std::filesystem::is_directory(packageRoot, ec) || ec) return false;
    std::ifstream input(packageRoot / "manifest.txt", std::ios::binary);
    std::ostringstream buffer;
    if (!input || !(buffer << input.rdbuf())) return false;
    const auto status = parseRuntimePackageManifest(buffer.str(), manifest);
    return status && manifest.packageID == packageID &&
           manifest.payload == RuntimePackagePayload::NativeProvider &&
           manifest.bootstrapRequired;
}

void installBundledBootstrapProviders(
    RuntimeBootstrapResult& result,
    UserlandRuntimeHost& host,
    std::string_view platform,
    std::string_view architecture,
    std::unordered_set<std::string>& installedPackageIDs) {
    const char* rawRoot = std::getenv("MOSAIC_RUNTIME_PROVIDER_BUNDLE_ROOT");
    if (rawRoot == nullptr || rawRoot[0] == '\0') return;

    std::error_code ec;
    const auto bundleRoot = std::filesystem::weakly_canonical(rawRoot, ec);
    if (ec || !std::filesystem::is_directory(bundleRoot, ec) || ec) return;

    std::vector<std::filesystem::path> packageRoots;
    for (std::filesystem::directory_iterator iterator(bundleRoot, ec), end;
         !ec && iterator != end; iterator.increment(ec)) {
        if (iterator->is_directory(ec) && !ec) packageRoots.push_back(iterator->path());
    }
    if (ec) return;
    std::sort(packageRoots.begin(), packageRoots.end());

    for (const auto& packageRoot : packageRoots) {
        const auto fallbackID = packageRoot.filename().string();
        std::ifstream input(packageRoot / "manifest.txt", std::ios::binary);
        std::ostringstream buffer;
        if (!input || !(buffer << input.rdbuf())) {
            result.failures.push_back({fallbackID, "embedded runtime manifest missing"});
            continue;
        }

        RuntimePackageManifest manifest;
        const auto manifestStatus = parseRuntimePackageManifest(buffer.str(), manifest);
        if (!manifestStatus) {
            result.failures.push_back({fallbackID, manifestStatus.message});
            continue;
        }
        if (manifest.payload != RuntimePackagePayload::NativeProvider || !manifest.bootstrapRequired)
            continue;
        if (installedPackageIDs.contains(manifest.packageID)) continue;

        const auto artifact = selectRuntimeArtifact(manifest, platform, architecture);
        if (!artifact.has_value()) {
            result.failures.push_back({manifest.packageID,
                                       "embedded bootstrap has no matching platform artifact"});
            continue;
        }

        std::shared_ptr<DynamicRuntimeAdapter> adapter;
        const auto loadStatus = DynamicRuntimeAdapter::load(
            manifest, *artifact, packageRoot, adapter);
        if (!loadStatus) {
            result.failures.push_back({manifest.packageID, loadStatus.message});
            continue;
        }
        if (!host.installRuntime(adapter)) {
            result.failures.push_back({manifest.packageID,
                                       "runtime command/alias collision during embedded bootstrap"});
            continue;
        }
        installedPackageIDs.insert(manifest.packageID);
        ++result.installedAdapters;
    }
}

}  // namespace

RuntimeBootstrapResult bootstrapActiveRuntimePackages(
    RuntimePackageStore& store,
    UserlandRuntimeHost& host,
    std::string_view platform,
    std::string_view architecture) {
    RuntimeBootstrapResult result;
    std::unordered_set<std::string> installedPackageIDs;
    for (const auto& packageID : store.packageIDs()) {
        RuntimePackageManifest manifest;
        const auto manifestStatus = store.activeManifest(packageID, manifest);
        if (!manifestStatus) {
            result.failures.push_back({packageID, manifestStatus.message});
            continue;
        }

        // The package store now carries both executable providers and immutable
        // compatibility data. Only providers participate in command bootstrap;
        // compatibility packs are consumed by ShimRegistry from the active view.
        if (manifest.payload != RuntimePackagePayload::NativeProvider) continue;

        // A newly installed Mosaic build may contain a newer signed bootstrap
        // baseline than the metadata still ACTIVE in Application Support. Prefer
        // that immutable app-bundle provider immediately; this avoids keeping old
        // process/runtime behavior alive until the network catalog catches up.
        RuntimePackageManifest bundledManifest;
        std::filesystem::path bundledRoot;
        if (bundledBootstrapProvider(packageID, bundledManifest, bundledRoot) &&
            compareRuntimeVersions(manifest.version, bundledManifest.version) < 0) {
            const auto bundledArtifact =
                selectRuntimeArtifact(bundledManifest, platform, architecture);
            if (bundledArtifact.has_value()) {
                std::shared_ptr<DynamicRuntimeAdapter> bundledAdapter;
                const auto bundledStatus = DynamicRuntimeAdapter::load(
                    bundledManifest, *bundledArtifact, bundledRoot, bundledAdapter);
                if (bundledStatus && host.installRuntime(bundledAdapter)) {
                    installedPackageIDs.insert(bundledManifest.packageID);
                    ++result.installedAdapters;
                    continue;
                }
                if (!bundledStatus)
                    result.failures.push_back({packageID, bundledStatus.message});
            }
        }

        const auto artifact = selectRuntimeArtifact(manifest, platform, architecture);
        if (!artifact.has_value()) {
            result.failures.push_back({packageID, "active package has no matching platform artifact"});
            continue;
        }
        const auto version = store.activeVersion(packageID);
        if (!version.has_value()) {
            result.failures.push_back({packageID, "active version disappeared during bootstrap"});
            continue;
        }
        std::shared_ptr<DynamicRuntimeAdapter> adapter;
        const auto loadStatus = DynamicRuntimeAdapter::load(
            manifest, *artifact, store.packageVersionRoot(packageID, *version), adapter);
        if (!loadStatus) {
            result.failures.push_back({packageID, loadStatus.message});
            continue;
        }
        if (!host.installRuntime(adapter)) {
            result.failures.push_back({packageID, "runtime command/alias collision during bootstrap"});
            continue;
        }
        installedPackageIDs.insert(manifest.packageID);
        ++result.installedAdapters;
    }

    // iOS can execute only code signed into the application bundle. Embedded
    // bootstrap providers are therefore the trusted baseline even before the
    // package store has an ACTIVE metadata entry (for example after adding a
    // new bootstrap utility in an app update). ACTIVE packages win; only
    // missing/failed package IDs fall back to their signed bundled provider; a
    // newer signed baseline is selected above even when older ACTIVE metadata exists.
    installBundledBootstrapProviders(
        result, host, platform, architecture, installedPackageIDs);
    return result;
}

}  // namespace mosaic::runtime
