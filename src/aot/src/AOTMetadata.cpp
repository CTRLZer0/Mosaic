/*
 * Mosaic — AOT source metadata contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded line-based AOT metadata codec and source stamping.
 * Changelog:
 * - 2026-09-01: persist optional multi-source producer freshness tokens.
 * - 2026-09-01: publish through the shared core atomic-file transaction.
 * - 2026-09-01: share atomic metadata publication with translated AOT caches.
 * - 2026-08-30: initial shared metadata contract.
 */
#include <mosaic/aot/AOTMetadata.h>

#include <charconv>
#include <fstream>
#include <limits>
#include <utility>

#include <mosaic/core/AtomicFile.h>

namespace mosaic::aot {
namespace {

constexpr size_t kMetadataMaxBytes = 4096;
constexpr size_t kProducerTokenMaxBytes = 1024;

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

bool validProducerToken(std::string_view token) noexcept {
    if (token.size() > kProducerTokenMaxBytes) return false;
    for (const unsigned char character : token) {
        const bool alphaNumeric =
            (character >= 'a' && character <= 'z') ||
            (character >= 'A' && character <= 'Z') ||
            (character >= '0' && character <= '9');
        if (!alphaNumeric && character != '.' && character != '_' &&
            character != '-' && character != ':') {
            return false;
        }
    }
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
    std::string text = "format=" + std::to_string(metadata.formatVersion) + "\n" +
                       "source_size=" + std::to_string(metadata.source.size) + "\n" +
                       "source_modified=" + std::to_string(metadata.source.modifiedTicks) + "\n";
    if (!metadata.producerToken.empty()) {
        text += "producer_token=" + metadata.producerToken + "\n";
    }
    return text;
}

bool decodeAOTMetadata(std::string_view text, AOTMetadata& metadata) noexcept {
    if (text.empty() || text.size() > kMetadataMaxBytes) return false;

    AOTMetadata parsed;
    bool haveFormat = false;
    bool haveSize = false;
    bool haveModified = false;
    bool haveProducerToken = false;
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
            } else if (key == "producer_token") {
                if (haveProducerToken || !validProducerToken(value)) return false;
                parsed.producerToken.assign(value);
                haveProducerToken = true;
            } else {
                return false;
            }
        }
        if (end == std::string_view::npos) break;
        offset = end + 1;
    }

    if (!haveFormat || !haveSize || !haveModified || parsed.formatVersion == 0) return false;
    metadata = std::move(parsed);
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
                        uint32_t requiredFormatVersion,
                        std::string_view requiredProducerToken) noexcept {
    return metadata.formatVersion == requiredFormatVersion &&
           metadata.source.size == source.size &&
           metadata.source.modifiedTicks == source.modifiedTicks &&
           metadata.producerToken == requiredProducerToken;
}

core::Status writeAOTMetadataAtomically(const std::filesystem::path& path,
                                        const AOTMetadata& metadata) {
    if (!validProducerToken(metadata.producerToken)) {
        return failure(core::StatusCode::InvalidFormat,
                       "AOT producer freshness token is invalid");
    }
    const std::string contents = encodeAOTMetadata(metadata);
    if (contents.size() > kMetadataMaxBytes) {
        return failure(core::StatusCode::InvalidFormat, "AOT metadata exceeds size limit");
    }

    core::AtomicFilePublisher publisher;
    auto status = core::AtomicFilePublisher::prepare(path, publisher);
    if (!status) return status;
    {
        std::ofstream stream(publisher.temporaryPath(), std::ios::out | std::ios::trunc);
        if (!stream || !(stream << contents) || !stream.flush()) {
            return failure(core::StatusCode::InternalError, "unable to write AOT metadata");
        }
    }
    return publisher.commit();
}

}  // namespace mosaic::aot
