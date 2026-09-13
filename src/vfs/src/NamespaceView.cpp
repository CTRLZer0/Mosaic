/*
 * Mosaic — guest namespace views over canonical VFS storage.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/vfs/NamespaceView.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <utility>

namespace mosaic::vfs {
namespace {

std::optional<std::string> normalizeAbsolute(std::string_view raw) {
    if (raw.empty() || raw.front() != '/') return std::nullopt;
    std::filesystem::path input(raw);
    std::filesystem::path output("/");
    for (const auto& component : input) {
        const std::string part = component.generic_string();
        if (part.empty() || part == "/" || part == ".") continue;
        if (part == "..") {
            output = output.parent_path();
            if (output.empty()) output = "/";
            continue;
        }
        output /= component;
    }
    return output.lexically_normal().generic_string();
}
bool withinPrefix(std::string_view path, std::string_view prefix) {
    if (prefix == "/") return !path.empty() && path.front() == '/';
    if (path == prefix) return true;
    return path.size() > prefix.size() && path.starts_with(prefix) &&
           path[prefix.size()] == '/';
}

std::string replacePrefix(std::string_view path,
                          std::string_view from,
                          std::string_view to) {
    std::string result(to);
    if (path.size() > from.size()) result.append(path.substr(from.size()));
    return result.empty() ? "/" : result;
}

std::string sanitizedUsername(std::string username) {
    if (username.empty()) return "mosaic";
    for (char& character : username) {
        const unsigned char value = static_cast<unsigned char>(character);
        if (!std::isalnum(value) && character != '_' && character != '-') character = '_';
    }
    return username;
}

void sortMostSpecific(std::vector<NamespaceViewMount>& mounts,
                      bool canonical) {
    std::stable_sort(mounts.begin(), mounts.end(), [canonical](const auto& left, const auto& right) {
        const auto& a = canonical ? left.canonicalPrefix : left.guestPrefix;
        const auto& b = canonical ? right.canonicalPrefix : right.guestPrefix;
        return a.size() > b.size();
    });
}

}  // namespace
NamespaceView NamespaceView::create(NamespaceViewKind kind, std::string username) {
    NamespaceView view;
    view.kind_ = kind;
    view.username_ = sanitizedUsername(std::move(username));

    switch (kind) {
        case NamespaceViewKind::Mosaic:
            view.mounts_ = {
                {"/Applications", "/Applications"}, {"/Files", "/Files"},
                {"/AppData", "/AppData"}, {"/Shared", "/Shared"},
            };
            break;
        case NamespaceViewKind::MacOS:
            view.mounts_ = {
                {"/Applications", "/Applications"},
                {"/Files", "/Users/" + view.username_ + "/Documents"},
                {"/AppData", "/Users/" + view.username_ + "/Library/Containers"},
                {"/Shared", "/Users/Shared"},
            };
            break;
        case NamespaceViewKind::IOS:
            view.mounts_ = {
                {"/Applications", "/var/containers/Bundle/Application"},
                {"/AppData", "/var/mobile/Containers/Data/Application"},
                {"/Files", "/var/mobile/Documents"},
                {"/Shared", "/var/mobile/Shared"},
            };
            break;
        case NamespaceViewKind::Android:
            view.mounts_ = {
                {"/Applications", "/data/app"},
                {"/AppData", "/data/user/0"},
                {"/Files", "/storage/emulated/0"},
                {"/Shared", "/mnt/mosaic/shared"},
            };
            break;
    }
    sortMostSpecific(view.mounts_, true);
    return view;
}
std::optional<std::string> NamespaceView::guestPathForCanonical(
    std::string_view canonicalPath) const {
    const auto normalized = normalizeAbsolute(canonicalPath);
    if (!normalized.has_value()) return std::nullopt;
    if (*normalized == "/") return std::string("/");
    for (const auto& mount : mounts_) {
        if (withinPrefix(*normalized, mount.canonicalPrefix)) {
            return replacePrefix(*normalized, mount.canonicalPrefix, mount.guestPrefix);
        }
    }
    return normalized;
}

std::optional<std::string> NamespaceView::canonicalPathForGuest(
    std::string_view guestPath) const {
    const auto normalized = normalizeAbsolute(guestPath);
    if (!normalized.has_value()) return std::nullopt;
    if (*normalized == "/") return std::string("/");

    auto mounts = mounts_;
    sortMostSpecific(mounts, false);
    for (const auto& mount : mounts) {
        if (withinPrefix(*normalized, mount.guestPrefix)) {
            return replacePrefix(*normalized, mount.guestPrefix, mount.canonicalPrefix);
        }
    }
    return normalized;
}

}  // namespace mosaic::vfs
