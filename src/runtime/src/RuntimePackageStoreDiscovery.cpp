/*
 * Mosaic — runtime package store discovery.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Enumerates valid package identities installed in the runtime store.
 * Changelog: 2026-08-29 — initial implementation.
 */
#include <mosaic/runtime/RuntimePackageStore.h>

#include <algorithm>

namespace mosaic::runtime {

std::vector<std::string> RuntimePackageStore::packageIDs() const {
    std::vector<std::string> result;
    std::error_code ec;
    if (!std::filesystem::is_directory(root_, ec) || ec) return result;
    for (const auto& entry : std::filesystem::directory_iterator(root_, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec) || ec) {
            ec.clear();
            continue;
        }
        const std::string name = entry.path().filename().string();
        if (name == ".staging" || !validComponent(name)) continue;
        if (!activeVersion(name).has_value()) continue;
        result.push_back(name);
    }
    std::sort(result.begin(), result.end());
    return result;
}

}  // namespace mosaic::runtime
