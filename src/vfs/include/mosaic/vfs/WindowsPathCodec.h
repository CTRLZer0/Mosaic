/*
 * Mosaic — reversible Darwin filename codec for Windows hosts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace mosaic::vfs {

/// Returns true when a Darwin path component cannot be represented faithfully
/// as a regular Win32/NTFS filename, or collides with Mosaic's escape prefix.
[[nodiscard]] bool requiresWindowsFilenameEncoding(std::string_view component) noexcept;

/// Encodes one Darwin path component into a collision-free Windows filename.
/// Safe components are returned byte-for-byte unchanged.
[[nodiscard]] std::string encodeDarwinFilenameForWindows(std::string_view component);

/// Decodes a physical Windows filename produced by the function above.
/// Unencoded names are returned unchanged; malformed Mosaic escapes fail.
[[nodiscard]] std::optional<std::string> decodeWindowsFilenameForDarwin(
    std::string_view component);

/// Encodes a slash-separated relative Darwin symlink target while preserving
/// '.' and '..' path operators. Absolute paths are intentionally unsupported.
[[nodiscard]] std::optional<std::string> encodeDarwinRelativePathForWindows(
    std::string_view path);

} // namespace mosaic::vfs
