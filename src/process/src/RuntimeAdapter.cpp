/*
 * Mosaic — embedded userland runtime adapter registration.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Adapts embedded runtime instances to Mosaic's ToolRegistry while
 *         preserving adapter lifetime and atomic alias registration.
 * Changelog:
 * - 2026-08-29: forward caller-runtime context through ToolRegistry.
 * - 2026-08-29: use one atomic registry batch for runtime command aliases.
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

    std::vector<ToolRegistry::Registration> registrations;
    registrations.reserve(names.size());
    const std::string description = descriptor.displayName.empty()
        ? "embedded runtime"
        : descriptor.displayName;
    for (const auto& name : names) {
        registrations.push_back(ToolRegistry::Registration{
            name,
            [adapter](const CommandRuntime* callerRuntime,
                      const std::vector<std::string>& arguments,
                      CommandEnvironment& environment,
                      std::string_view standardInput) {
                return adapter->invokeWithRuntime(
                    callerRuntime, arguments, environment, standardInput);
            },
            description,
        });
    }
    return registry.registerTools(std::move(registrations));
}

}  // namespace mosaic::process
