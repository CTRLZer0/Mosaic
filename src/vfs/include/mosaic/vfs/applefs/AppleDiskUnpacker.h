/*
 * Mosaic — Apple disk image and filesystem unpacker
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * This file is part of Mosaic. It exposes the dependency-free, read-only
 * UDIF/HFS+/HFSX/APFS unpacking API. The implementation deliberately treats
 * disk images as hostile input: callers receive explicit errors instead of
 * partially trusted output when structural limits or arithmetic guards fail.
 *
 * Changelog:
 *   2026-08-27: Initial unpacker API.
 *   2026-08-27: Ignore HFS+ private metadata directories during extraction.
 *   2026-08-28: Support bzip2-compressed UDBZ DMGs.
 *   2026-12-16: Report and skip HFS+ symlinks escaping the output root.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace mosaic::vfs::applefs {

enum class FileSystemKind : std::uint8_t {
    Unknown,
    HFSPlus,
    HFSX,
    APFS,
};

enum class ErrorCode : std::uint8_t {
    Ok,
    Io,
    InvalidFormat,
    Unsupported,
    Corrupt,
    Bounds,
    LimitExceeded,
    UnsafePath,
};

struct Status {
    ErrorCode code = ErrorCode::Ok;
    std::string message;

    [[nodiscard]] explicit operator bool() const noexcept { return code == ErrorCode::Ok; }
    [[nodiscard]] static Status ok() { return {}; }
};

struct UnpackOptions {
    // Hard cap for bytes written by one unpack operation. It bounds malformed
    // logical sizes and also provides a caller-controlled decompression-bomb gate.
    std::uint64_t maxOutputBytes = 64ull * 1024ull * 1024ull * 1024ull;
    std::uint64_t maxFileBytes = 16ull * 1024ull * 1024ull * 1024ull;
    std::size_t maxPathDepth = 128;
    std::size_t maxTreeDepth = 64;
    std::size_t maxRecords = 4'000'000;
    std::size_t maxCachedRunBytes = 64u * 1024u * 1024u;
    bool overwrite = false;
    std::function<void(std::uint64_t processedBytes, std::uint64_t totalBytes)> progress;
};

struct UnpackReport {
    bool sourceWasUDIF = false;
    FileSystemKind fileSystem = FileSystemKind::Unknown;
    std::uint64_t files = 0;
    std::uint64_t directories = 0;
    std::uint64_t symlinks = 0;
    std::uint64_t bytesWritten = 0;
    std::vector<std::string> warnings;
};

class AppleDiskUnpacker final {
public:
    // Opens an ordinary raw disk image or a UDIF/DMG. If a partition map is
    // present, the first supported HFS+/HFSX/APFS partition is selected.
    [[nodiscard]] static Status inspect(const std::filesystem::path& image,
                                        FileSystemKind& kind,
                                        bool& isUDIF);

    // Recursively extracts regular files, directories and supported symlinks.
    // Source images are never modified. Paths containing traversal components,
    // embedded NULs or platform separators are rejected before filesystem I/O.
    // Symlinks that cannot be materialized inside the output root are skipped
    // and reported through UnpackReport::warnings.
    [[nodiscard]] static Status unpack(const std::filesystem::path& image,
                                       const std::filesystem::path& destination,
                                       const UnpackOptions& options = {},
                                       UnpackReport* report = nullptr);
};

}  // namespace mosaic::vfs::applefs
