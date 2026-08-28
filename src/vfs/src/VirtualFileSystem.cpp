/*
 * Mosaic — virtual filesystem routing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: allocation-minimal longest-prefix mount resolution.
 * Changelog:
 * - 2026-08-28: make classify() allocation-free by reusing a mount-only lookup.
 * - 2026-08-28: avoid repeated substring allocations during path lookup.
 */
#include <mosaic/vfs/VirtualFileSystem.h>

namespace mosaic::vfs {

void VirtualFileSystem::mount(std::string_view guestPath, std::string_view hostPath) {
    mounts_[std::string(guestPath)] = std::string(hostPath);
}

std::optional<VirtualFileSystem::MountMatch> VirtualFileSystem::matchMount(
    std::string_view guestPath) const noexcept {
    if (guestPath.empty()) return std::nullopt;

    // Walk parent components only as string_views. This performs no heap
    // allocation and is shared by both classify() and resolve().
    size_t candidateLength = guestPath.size();
    while (candidateLength > 0) {
        const std::string_view candidate = guestPath.substr(0, candidateLength);
        if (const auto found = mounts_.find(candidate); found != mounts_.end()) {
            if (found->second.empty()) return std::nullopt;
            return MountMatch{&found->second, candidateLength};
        }

        if (candidateLength == 1 && guestPath.front() == '/') break;
        const auto slash = guestPath.rfind('/', candidateLength - 1);
        if (slash == std::string_view::npos) break;
        candidateLength = slash == 0 ? 1 : slash;
    }
    return std::nullopt;
}

std::optional<std::string> VirtualFileSystem::resolve(std::string_view guestPath) const {
    const auto match = matchMount(guestPath);
    if (!match.has_value()) return std::nullopt;

    std::string resolved;
    resolved.reserve(match->hostPath->size() + guestPath.size() - match->guestPrefixLength);
    resolved.append(*match->hostPath);
    resolved.append(guestPath.substr(match->guestPrefixLength));
    return resolved;
}

PathClass VirtualFileSystem::classify(std::string_view guestPath) const {
    return matchMount(guestPath).has_value() ? PathClass::HostBacked : PathClass::NotFound;
}

}  // namespace mosaic::vfs
