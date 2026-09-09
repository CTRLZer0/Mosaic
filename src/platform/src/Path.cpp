/*
 * Mosaic — host filesystem path normalization.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/platform/Path.h>

#include <algorithm>
#include <system_error>

namespace mosaic::platform {

std::filesystem::path hostFilesystemPath(const std::filesystem::path& input) {
#if defined(_WIN32)
    auto path = input;
    std::error_code error;
    if (!path.is_absolute()) path = std::filesystem::absolute(path, error);
    if (error) return input;
    path = path.lexically_normal();

    auto native = path.native();
    std::replace(native.begin(), native.end(), L'/', L'\\');
    if (native.starts_with(L"\\\\?\\")) return std::filesystem::path(std::move(native));
    if (native.starts_with(L"\\\\"))
        native = L"\\\\?\\UNC\\" + native.substr(2);
    else
        native = L"\\\\?\\" + native;
    return std::filesystem::path(std::move(native));
#else
    return input;
#endif
}

}  // namespace mosaic::platform
