/*
 * Mosaic — virtual filesystem routing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: guest-to-host mount resolution.
 * Changelog:
 * - 2026-08-28: separate mount classification from resolved-path allocation.
 * - 2026-08-28: make mount lookup allocation-minimal and hash-backed.
 */
#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mosaic::vfs {

struct MountPoint {
    std::string guestPath;
    std::string hostPath;
};

enum class PathClass {
    GuestOnly,
    HostBacked,
    NotFound,
};

struct TransparentPathHash {
    using is_transparent = void;

    size_t operator()(std::string_view value) const noexcept {
        return std::hash<std::string_view>{}(value);
    }

    size_t operator()(const std::string& value) const noexcept {
        return (*this)(std::string_view(value));
    }
};

class VirtualFileSystem {
  public:
    void mount(std::string_view guestPath, std::string_view hostPath);
    std::optional<std::string> resolve(std::string_view guestPath) const;
    std::optional<std::string> virtualize(std::string_view hostPath) const;
    PathClass classify(std::string_view guestPath) const;

  private:
    struct MountMatch {
        const std::string* hostPath = nullptr;
        size_t guestPrefixLength = 0;
    };

    std::optional<MountMatch> matchMount(std::string_view guestPath) const noexcept;

    std::unordered_map<std::string, std::string, TransparentPathHash, std::equal_to<>> mounts_;
};

} // namespace mosaic::vfs
