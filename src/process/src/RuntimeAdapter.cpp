/*
 * Mosaic — embedded userland runtime adapter registration.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Adapts embedded runtime instances to Mosaic's ToolRegistry while
 *         preserving adapter lifetime and atomic alias registration.
 * Changelog:
 * - 2026-08-29: initial runtime adapter registration helper.
 */
#include <mosaic/process/RuntimeAdapter.h>
#include <mosaic/process/ToolRegistry.h>

#include <algorithm>
#include <utility>

namespace mosaic::process {

bool registerRuntimeAdapter(ToolRegistry& registry,
                            const std::shared_ptr<RuntimeAdapter>& adapter) {
    if (adapter == nullptr) return false;

    const RuntimeDescriptor descriptor = adapter->descriptor();
    if (descriptor.command.empty()) return false;

    std::vector<std::string> names;
    names.reserve(1 + descriptor.aliases.size());
    names.push_back(descriptor.command);
    names.insert(names.end(), descriptor.aliases.begin(), descriptor.aliases.end());
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());

    std::vector<std::string> registered;
    registered.reserve(names.size());
    for (const auto& name : names) {
        const std::string description = descriptor.displayName.empty()
            ? "embedded runtime"
            : descriptor.displayName;
        const bool inserted = registry.registerTool(
            name,
            [adapter](const std::vector<std::string>& arguments,
                      CommandEnvironment& environment,
                      std::string_view standardInput) {
                return adapter->invoke(arguments, environment, standardInput);
            },
            description);
        if (!inserted) {
            for (const auto& rollback : registered) registry.unregisterTool(rollback);
            return false;
        }
        registered.push_back(name);
    }
    return true;
}

}  // namespace mosaic::process
