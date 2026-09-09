/*
 * Mosaic — portable Apple archive unpacker.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Core XAR/XIP/PBZX/CPIO backend shared by all Mosaic frontends.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace mosaic::packaging::archive {

enum class ErrorCode {
    Ok = 0,
    Io,
    InvalidFormat,
    Corrupt,
    Unsupported,
    Bounds,
    LimitExceeded,
};

struct Status {
    ErrorCode code = ErrorCode::Ok;
    std::string message;
    [[nodiscard]] explicit operator bool() const noexcept {
        return code == ErrorCode::Ok;
    }
    [[nodiscard]] static Status ok() { return {}; }
};

struct ExtractOptions {
    std::uint64_t maxTocBytes = 64ull * 1024ull * 1024ull;
    std::uint64_t maxBlockBytes = 64ull * 1024ull * 1024ull;
    std::uint64_t maxCompressedBlockBytes = 96ull * 1024ull * 1024ull;
    std::uint64_t maxOutputBytes = 64ull * 1024ull * 1024ull * 1024ull;
    std::uint64_t maxFileBytes = 16ull * 1024ull * 1024ull * 1024ull;
    std::uint64_t maxEntries = 2'000'000;
    std::function<void(std::uint64_t processedBytes,
                       std::uint64_t totalBytes)> progress;
};

struct ExtractReport {
    std::uint64_t files = 0;
    std::uint64_t directories = 0;
    std::uint64_t symlinks = 0;
    std::uint64_t hardlinks = 0;
    std::uint64_t bytesWritten = 0;
    std::vector<std::filesystem::path> applicationBundles;
};
class AppleArchiveUnpacker {
public:
    /// Streams an Apple XIP directly from its XAR Content member into the
    /// destination. The decoded CPIO is not staged as a giant temporary file.
    [[nodiscard]] static Status unpackXip(
        const std::filesystem::path& xip,
        const std::filesystem::path& destination,
        const ExtractOptions& options = {},
        ExtractReport* report = nullptr);

    /// Extracts one regular XAR member selected by final path component.
    [[nodiscard]] static Status extractXarMember(
        const std::filesystem::path& xar,
        std::string_view basename,
        const std::filesystem::path& output,
        const ExtractOptions& options = {});
};

} // namespace mosaic::packaging::archive
