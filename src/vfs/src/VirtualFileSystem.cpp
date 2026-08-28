/*
 * Mosaic — virtual filesystem routing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-minimal longest-prefix mount resolution.
 * Changelog:
 * - 2026-08-28: avoid repeated substring allocations during path lookup.
 */
#include <mosaic/vfs/VirtualFileSystem.h>

namespace mosaic::vfs {

void VirtualFileSystem::mount(std::string_view guestPath, std::string_view hostPath) {
    mounts_[std::string(guestPath)] = std::string(hostPath);
}

std::optional<std::string> VirtualFileSystem::resolve(std::string_view guestPath) const {
    if (guestPath.empty()) return std::nullopt;

    // Walk parent components as string_views. The previous implementation
    // allocated a new std::string for every parent candidate, which is costly
    // when file-heavy applications resolve thousands of paths during startup.
    size_t candidateLength = guestPath.size();
    while (candidateLength > 0) {
        const std::string_view candidate = guestPath.substr(0, candidateLength);
        if (const auto found = mounts_.find(candidate); found != mounts_.end()) {
            if (found->second.empty()) return std::nullopt;
            std::string resolved;
            resolved.reserve(found->second.size() + guestPath.size() - candidateLength);
            resolved.append(found->second);
            resolved.append(guestPath.substr(candidateLength));
            return resolved;
        }

        if (candidateLength == 1 && guestPath.front() == '/') break;
        const auto slash = guestPath.rfind('/', candidateLength - 1);
        if (slash == std::string_view::npos) break;
        candidateLength = slash == 0 ? 1 : slash;
    }
    return std::nullopt;
}

PathClass VirtualFileSystem::classify(std::string_view guestPath) const {
    return resolve(guestPath).has_value() ? PathClass::HostBacked : PathClass::NotFound;
}

}  // namespace mosaic::vfs
