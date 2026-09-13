/*
 * Mosaic — guest namespace views over canonical VFS storage.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mosaic::vfs {

enum class NamespaceViewKind : uint8_t {
    Mosaic = 0,
    MacOS,
    IOS,
    Android,
};

struct NamespaceViewMount {
    std::string canonicalPrefix;
    std::string guestPrefix;
};

class NamespaceView {
public:
    static NamespaceView create(NamespaceViewKind kind,
                                std::string username = "mosaic");
    NamespaceViewKind kind() const noexcept { return kind_; }
    const std::string& username() const noexcept { return username_; }
    const std::vector<NamespaceViewMount>& mounts() const noexcept { return mounts_; }

    std::optional<std::string> guestPathForCanonical(
        std::string_view canonicalPath) const;
    std::optional<std::string> canonicalPathForGuest(
        std::string_view guestPath) const;

private:
    NamespaceViewKind kind_ = NamespaceViewKind::Mosaic;
    std::string username_;
    std::vector<NamespaceViewMount> mounts_;
};

}  // namespace mosaic::vfs
