/*
 * Mosaic — active runtime bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Discovers ACTIVE runtime packages and registers their adapters with
 *         a UserlandRuntimeHost without hard-coded runtime/version knowledge.
 * Changelog: 2026-08-29 — initial bootstrap contract.
 */
#pragma once

#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/runtime/RuntimePackageStore.h>
#include <mosaic/runtime/UserlandRuntime.h>

namespace mosaic::runtime {

struct RuntimeBootstrapFailure {
    std::string packageID;
    std::string message;
};

struct RuntimeBootstrapResult {
    size_t installedAdapters = 0;
    std::vector<RuntimeBootstrapFailure> failures;
};

/// Loads all ACTIVE packages matching platform/architecture. Individual broken
/// packages are reported but do not prevent unrelated runtimes from loading.
RuntimeBootstrapResult bootstrapActiveRuntimePackages(
    RuntimePackageStore& store,
    UserlandRuntimeHost& host,
    std::string_view platform,
    std::string_view architecture);

}  // namespace mosaic::runtime
