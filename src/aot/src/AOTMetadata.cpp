/*
 * Mosaic — AOT source metadata contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded line-based AOT metadata codec and source stamping.
 * Changelog:
 * - 2026-09-01: share atomic metadata publication with translated AOT caches.
 * - 2026-08-30: initial shared metadata contract.
 */
#include <mosaic/aot/AOTMetadata.h>

#include <charconv>
#include <chrono>
#include <fstream>
#include <limits>

namespace mosaic::aot {
namespace {

constexpr size_t kMetadataMaxBytes = 4096;

core::Status failure(core::StatusCode code, std::string_view message) {
    return core::Status::error(code, message);
}

template <typename T>
bool parseInteger(std::string_view value, T& out) noexcept {
    if (value.empty()) return false;
    const char* begin = value.data();
    const char* end = begin + value.size();
    T parsed{};
    const auto result = std::from_chars(begin, end, parsed);
    if (result.ec != std::errc{} || result.ptr != end) return false;
    out = parsed;
    return true;
}

}  // namespace

core::Status aotSourceStamp(const std::filesystem::path& path, AOTSourceStamp& stamp) {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || !std::filesystem::is_regular_file(status)) {
        return failure(core::StatusCode::NotFound, "AOT source executable not found");
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error) return failure(core::StatusCode::InternalError, "unable to stat AOT source executable");
    const auto modified = std::filesystem::last_write_time(path, error);
    if (error) return failure(core::StatusCode::InternalError, "unable to read AOT source timestamp");

    stamp.size = size;
    const auto ticks = modified.time_since_epoch().count();
    if (ticks > std::numeric_limits<int64_t>::max() || ticks < std::numeric_limits<int64_t>::min()) {
        return failure(core::StatusCode::Unsupported, "AOT source timestamp cannot be represented");
    }
    stamp.modifiedTicks = static_cast<int64_t>(ticks);
    return core::Status::ok();
}

std::string encodeAOTMetadata(const AOTMetadata& metadata) {
    return "format=" + std::to_string(metadata.formatVersion) + "\n" +
           "source_size=" + std::to_string(metadata.source.size) + "\n" +
           "source_modified=" + std::to_string(metadata.source.modifiedTicks) + "\n";
}

bool decodeAOTMetadata(std::string_view text, AOTMetadata& metadata) noexcept {
    if (text.empty() || text.size() > kMetadataMaxBytes) return false;

    AOTMetadata parsed;
    bool haveFormat = false;
    bool haveSize = false;
    bool haveModified = false;
    size_t offset = 0;
    while (offset < text.size()) {
        const size_t end = text.find('\n', offset);
        std::string_view line = end == std::string_view::npos
                                    ? text.substr(offset)
                                    : text.substr(offset, end - offset);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!line.empty()) {
            const size_t separator = line.find('=');
            if (separator == std::string_view::npos || separator == 0) return false;
            const auto key = line.substr(0, separator);
            const auto value = line.substr(separator + 1);
            if (key == "format") {
                if (haveFormat || !parseInteger(value, parsed.formatVersion)) return false;
                haveFormat = true;
            } else if (key == "source_size") {
                if (haveSize || !parseInteger(value, parsed.source.size)) return false;
                haveSize = true;
            } else if (key == "source_modified") {
                if (haveModified || !parseInteger(value, parsed.source.modifiedTicks)) return false;
                haveModified = true;
            } else {
                return false;
            }
        }
        if (end == std::string_view::npos) break;
        offset = end + 1;
    }

    if (!haveFormat || !haveSize || !haveModified || parsed.formatVersion == 0) return false;
    metadata = parsed;
    return true;
}

bool loadAOTMetadata(const std::filesystem::path& path, AOTMetadata& metadata) noexcept {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) return false;
    const std::streampos end = stream.tellg();
    if (end < 0 || static_cast<uint64_t>(end) > kMetadataMaxBytes) return false;
    std::string contents(static_cast<size_t>(end), '\0');
    stream.seekg(0, std::ios::beg);
    if (!contents.empty() && !stream.read(contents.data(), static_cast<std::streamsize>(contents.size()))) {
        return false;
    }
    return decodeAOTMetadata(contents, metadata);
}

bool aotMetadataMatches(const AOTMetadata& metadata, const AOTSourceStamp& source,
                        uint32_t requiredFormatVersion) noexcept {
    return metadata.formatVersion == requiredFormatVersion &&
           metadata.source.size == source.size &&
           metadata.source.modifiedTicks == source.modifiedTicks;
}

core::Status writeAOTMetadataAtomically(const std::filesystem::path& path,
                                        const AOTMetadata& metadata) {
    const std::string contents = encodeAOTMetadata(metadata);
    if (contents.size() > kMetadataMaxBytes) {
        return failure(core::StatusCode::InvalidFormat, "AOT metadata exceeds size limit");
    }
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path temporary =
        path.string() + "." + std::to_string(static_cast<long long>(nonce)) + ".tmp";
    {
        std::ofstream stream(temporary, std::ios::out | std::ios::trunc);
        if (!stream || !(stream << contents) || !stream.flush()) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            return failure(core::StatusCode::InternalError,
                           "unable to write AOT metadata");
        }
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::filesystem::remove(temporary, error);
        return failure(core::StatusCode::InternalError,
                       "unable to publish AOT metadata");
    }
    return core::Status::ok();
}

}  // namespace mosaic::aot
