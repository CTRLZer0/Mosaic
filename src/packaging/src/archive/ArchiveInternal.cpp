/*
 * Mosaic — internal portable Apple archive helpers.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "ArchiveInternal.h"

#include <mosaic/platform/Path.h>
#include <mosaic/vfs/WindowsPathCodec.h>

#include <algorithm>

namespace mosaic::packaging::archive::detail {

FileSliceReader::FileSliceReader(const std::filesystem::path& file,
                                 std::uint64_t offset,
                                 std::uint64_t length)
    : offset_(offset), length_(length) {
    stream_.open(file, std::ios::binary);
    if (!stream_) {
        openStatus_ = fail(ErrorCode::Io, "cannot open archive source");
        return;
    }
    stream_.seekg(0, std::ios::end);
    const auto end = stream_.tellg();
    if (end < 0 || offset > static_cast<std::uint64_t>(end) ||
        length > static_cast<std::uint64_t>(end) - offset) {
        openStatus_ = fail(ErrorCode::Bounds, "archive slice exceeds source file");
        return;
    }
    stream_.seekg(static_cast<std::streamoff>(offset_), std::ios::beg);
    if (!stream_) {
        openStatus_ = fail(ErrorCode::Io, "cannot seek archive source");
        return;
    }
    openStatus_ = Status::ok();
}

Status FileSliceReader::read(std::span<std::byte> output,
                             std::size_t& bytesRead) {
    bytesRead = 0;
    if (!openStatus_) return openStatus_;
    if (position_ >= length_ || output.empty()) return Status::ok();
    const auto remaining = length_ - position_;
    const auto amount = static_cast<std::size_t>(
        std::min<std::uint64_t>(remaining, output.size()));
    stream_.read(reinterpret_cast<char*>(output.data()),
                 static_cast<std::streamsize>(amount));
    const auto got = stream_.gcount();
    if (got < 0) return fail(ErrorCode::Io, "negative archive read count");
    bytesRead = static_cast<std::size_t>(got);
    position_ += bytesRead;
    if (bytesRead != amount && !stream_.eof()) {
        return fail(ErrorCode::Io, "archive source read failed");
    }
    return Status::ok();
}
bool isSafeRelativeArchivePath(std::string_view path,
                               std::vector<std::string>& components) {
    components.clear();
    if (path.empty() || path.front() == '/' || path.find('\0') != std::string_view::npos ||
        path.find('\\') != std::string_view::npos) return false;
    std::size_t begin = 0;
    while (begin <= path.size()) {
        const auto end = path.find('/', begin);
        const auto part = path.substr(begin,
            end == std::string_view::npos ? path.size() - begin : end - begin);
        if (!part.empty() && part != ".") {
            if (part == "..") return false;
            components.emplace_back(part);
        }
        if (end == std::string_view::npos) break;
        begin = end + 1;
    }
    return !components.empty();
}
bool symlinkTargetStaysInside(std::string_view linkPath,
                              std::string_view target) {
    std::vector<std::string> link;
    if (!isSafeRelativeArchivePath(linkPath, link) || target.empty() ||
        target.front() == '/' || target.find('\0') != std::string_view::npos ||
        target.find('\\') != std::string_view::npos) return false;
    if (!link.empty()) link.pop_back();
    std::size_t begin = 0;
    while (begin <= target.size()) {
        const auto end = target.find('/', begin);
        const auto part = target.substr(begin,
            end == std::string_view::npos ? target.size() - begin : end - begin);
        if (part.empty() || part == ".") {
        } else if (part == "..") {
            if (link.empty()) return false;
            link.pop_back();
        } else {
            link.emplace_back(part);
        }
        if (end == std::string_view::npos) break;
        begin = end + 1;
    }
    return true;
}
std::filesystem::path appendComponents(
    const std::filesystem::path& root,
    const std::vector<std::string>& components) {
    auto path = mosaic::platform::hostFilesystemPath(root);
    for (const auto& component : components) {
#ifdef _WIN32
        const auto encoded = mosaic::vfs::encodeDarwinFilenameForWindows(component);
        std::u8string utf8;
        utf8.reserve(encoded.size());
        for (const unsigned char byte : encoded)
            utf8.push_back(static_cast<char8_t>(byte));
        path /= std::filesystem::path(utf8);
#else
        path /= std::filesystem::path(component);
#endif
    }
    return path;
}

} // namespace mosaic::packaging::archive::detail
