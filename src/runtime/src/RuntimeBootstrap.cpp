/*
 * Mosaic — active runtime bootstrap implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: ACTIVE package discovery, platform selection and adapter registration.
 * Changelog:
 * - 2026-08-29: ignore data-only compatibility packages in the executable provider bootstrap.
 * - 2026-08-29: initial implementation.
 */
#include <mosaic/runtime/RuntimeBootstrap.h>

#include <mosaic/runtime/DynamicRuntimeAdapter.h>

namespace mosaic::runtime {

RuntimeBootstrapResult bootstrapActiveRuntimePackages(
    RuntimePackageStore& store,
    UserlandRuntimeHost& host,
    std::string_view platform,
    std::string_view architecture) {
    RuntimeBootstrapResult result;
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
        ++result.installedAdapters;
    }
    return result;
}

}  // namespace mosaic::runtime
