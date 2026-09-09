/*
 * Mosaic — host filesystem path normalization.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Keeps host-specific path mechanics out of VFS, packaging and analysis code.
 */
#pragma once

#include <filesystem>

namespace mosaic::platform {

/// Returns a path suitable for native host file I/O. On Windows this promotes
/// absolute paths into the extended-length namespace so deep Darwin trees do
/// not inherit the legacy MAX_PATH boundary. Other hosts return the input.
std::filesystem::path hostFilesystemPath(const std::filesystem::path& path);

}  // namespace mosaic::platform
