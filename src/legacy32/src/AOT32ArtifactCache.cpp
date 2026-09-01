/*
 * Mosaic — deterministic Legacy32 AOT artifact cache.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32ArtifactCache.h>

#include <cerrno>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>

#include <fcntl.h>
#include <unistd.h>

namespace mosaic::legacy32 {
namespace {

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status notFound(std::string_view message) {
    return core::Status::error(core::StatusCode::NotFound, message);
}

core::Status ioError(std::string_view message) {
    return core::Status::error(core::StatusCode::InternalError, message);
}

bool isHex(char value) {
    return (value >= '0' && value <= '9') ||
           (value >= 'a' && value <= 'f') ||
           (value >= 'A' && value <= 'F');
}

core::Status normalizeIdentity(const AOT32CacheIdentity& source,
                               AOT32CacheIdentity& out) {
    out = source;
    if (out.sourceSHA256.size() != 64U) {
        return invalid("AOT32 cache source SHA-256 must contain exactly 64 hex digits");
    }
    for (char& value : out.sourceSHA256) {
        if (!isHex(value)) return invalid("AOT32 cache source SHA-256 contains a non-hex digit");
        value = static_cast<char>(std::tolower(static_cast<unsigned char>(value)));
    }
    if (out.sliceSize == 0U) return invalid("AOT32 cache slice size must be non-zero");
    if (out.sliceOffset > std::numeric_limits<uint64_t>::max() - out.sliceSize) {
        return invalid("AOT32 cache slice range overflows");
    }
    if (out.compilerVersion == 0U || out.executionABIVersion == 0U) {
        return invalid("AOT32 cache compiler/ABI versions must be non-zero");
    }
    if (out.compatibilityProfile.empty() || out.compatibilityProfile.size() > 128U) {
        return invalid("AOT32 cache compatibility profile length is invalid");
    }
    return core::Status::ok();
}

std::string hexProfile(std::string_view profile) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(profile.size() * 2U);
    for (const unsigned char value : profile) {
        result.push_back(digits[value >> 4U]);
        result.push_back(digits[value & 0x0FU]);
    }
    return result;
}

bool identityEqual(const AOT32CacheIdentity& lhs,
                   const AOT32CacheIdentity& rhs) {
    AOT32CacheIdentity a;
    AOT32CacheIdentity b;
    if (!normalizeIdentity(lhs, a) || !normalizeIdentity(rhs, b)) return false;
    return a.sourceSHA256 == b.sourceSHA256 &&
           a.sliceOffset == b.sliceOffset &&
           a.sliceSize == b.sliceSize &&
           a.compilerVersion == b.compilerVersion &&
           a.executionABIVersion == b.executionABIVersion &&
           a.compatibilityProfile == b.compatibilityProfile;
}

std::string encodeManifest(const AOT32ArtifactManifest& manifest) {
    AOT32CacheIdentity normalized;
    if (!normalizeIdentity(manifest.identity, normalized)) return {};
    std::ostringstream stream;
    stream << "format=1\n";
    stream << "source_sha256=" << normalized.sourceSHA256 << '\n';
    stream << "slice_offset=" << normalized.sliceOffset << '\n';
    stream << "slice_size=" << normalized.sliceSize << '\n';
    stream << "compiler_version=" << normalized.compilerVersion << '\n';
    stream << "execution_abi_version=" << normalized.executionABIVersion << '\n';
    stream << "compatibility_profile=" << hexProfile(normalized.compatibilityProfile) << '\n';
    stream << "block_count=" << manifest.blockCount << '\n';
    stream << "code_size=" << manifest.codeSize << '\n';
    stream << "seed_count=" << manifest.seedCount << '\n';
    stream << "unsupported_instruction_count=" << manifest.unsupportedInstructionCount << '\n';
    return stream.str();
}

bool parseU64(std::string_view text, uint64_t& value) {
    if (text.empty()) return false;
    uint64_t parsed = 0U;
    for (const char digit : text) {
        if (digit < '0' || digit > '9') return false;
        const uint64_t next = static_cast<uint64_t>(digit - '0');
        if (parsed > (std::numeric_limits<uint64_t>::max() - next) / 10U) return false;
        parsed = parsed * 10U + next;
    }
    value = parsed;
    return true;
}

bool parseU32(std::string_view text, uint32_t& value) {
    uint64_t parsed = 0U;
    if (!parseU64(text, parsed) || parsed > std::numeric_limits<uint32_t>::max()) return false;
    value = static_cast<uint32_t>(parsed);
    return true;
}

bool decodeHex(std::string_view text, std::string& value) {
    if ((text.size() & 1U) != 0U || text.size() > 256U) return false;
    auto nibble = [](char ch, uint8_t& out) {
        if (ch >= '0' && ch <= '9') out = static_cast<uint8_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') out = static_cast<uint8_t>(10 + ch - 'a');
        else if (ch >= 'A' && ch <= 'F') out = static_cast<uint8_t>(10 + ch - 'A');
        else return false;
        return true;
    };
    value.clear();
    value.reserve(text.size() / 2U);
    for (size_t index = 0U; index < text.size(); index += 2U) {
        uint8_t high = 0U;
        uint8_t low = 0U;
        if (!nibble(text[index], high) || !nibble(text[index + 1U], low)) return false;
        value.push_back(static_cast<char>((high << 4U) | low));
    }
    return true;
}

core::Status parseManifest(const std::string& path,
                           AOT32ArtifactManifest& manifest) {
    manifest = {};
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return notFound("AOT32 cache manifest does not exist");

    bool seenFormat = false;
    bool seenHash = false;
    bool seenOffset = false;
    bool seenSize = false;
    bool seenCompiler = false;
    bool seenABI = false;
    bool seenProfile = false;
    std::string line;
    size_t lineCount = 0U;
    while (std::getline(stream, line)) {
        if (++lineCount > 32U || line.size() > 1024U) {
            return invalid("AOT32 cache manifest exceeds safety limits");
        }
        const auto separator = line.find('=');
        if (separator == std::string::npos) return invalid("AOT32 cache manifest line is malformed");
        const std::string_view key(line.data(), separator);
        const std::string_view value(line.data() + separator + 1U,
                                     line.size() - separator - 1U);
        if (key == "format") {
            if (seenFormat || value != "1") return invalid("AOT32 cache manifest format is unsupported");
            seenFormat = true;
        } else if (key == "source_sha256") {
            if (seenHash) return invalid("AOT32 cache manifest repeats source hash");
            manifest.identity.sourceSHA256.assign(value);
            seenHash = true;
        } else if (key == "slice_offset") {
            if (seenOffset || !parseU64(value, manifest.identity.sliceOffset)) return invalid("AOT32 cache manifest slice offset is invalid");
            seenOffset = true;
        } else if (key == "slice_size") {
            if (seenSize || !parseU64(value, manifest.identity.sliceSize)) return invalid("AOT32 cache manifest slice size is invalid");
            seenSize = true;
        } else if (key == "compiler_version") {
            if (seenCompiler || !parseU32(value, manifest.identity.compilerVersion)) return invalid("AOT32 cache compiler version is invalid");
            seenCompiler = true;
        } else if (key == "execution_abi_version") {
            if (seenABI || !parseU32(value, manifest.identity.executionABIVersion)) return invalid("AOT32 cache ABI version is invalid");
            seenABI = true;
        } else if (key == "compatibility_profile") {
            if (seenProfile || !decodeHex(value, manifest.identity.compatibilityProfile)) return invalid("AOT32 cache profile encoding is invalid");
            seenProfile = true;
        } else if (key == "block_count") {
            if (!parseU64(value, manifest.blockCount)) return invalid("AOT32 cache block count is invalid");
        } else if (key == "code_size") {
            if (!parseU64(value, manifest.codeSize)) return invalid("AOT32 cache code size is invalid");
        } else if (key == "seed_count") {
            if (!parseU64(value, manifest.seedCount)) return invalid("AOT32 cache seed count is invalid");
        } else if (key == "unsupported_instruction_count") {
            if (!parseU64(value, manifest.unsupportedInstructionCount)) return invalid("AOT32 cache unsupported-instruction count is invalid");
        }
    }
    if (!stream.eof()) return invalid("AOT32 cache manifest could not be read completely");
    if (!(seenFormat && seenHash && seenOffset && seenSize && seenCompiler && seenABI && seenProfile)) {
        return invalid("AOT32 cache manifest is missing identity fields");
    }
    AOT32CacheIdentity normalized;
    return normalizeIdentity(manifest.identity, normalized);
}

core::Status syncFile(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return ioError("unable to open AOT32 cache file for fsync");
    const int result = ::fsync(fd);
    const int saved = errno;
    ::close(fd);
    if (result != 0) {
        (void)saved;
        return ioError("unable to fsync AOT32 cache file");
    }
    return core::Status::ok();
}

core::Status syncDirectory(const std::filesystem::path& directory) {
    const int fd = ::open(directory.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return ioError("unable to open AOT32 cache directory for fsync");
    const int result = ::fsync(fd);
    ::close(fd);
    return result == 0 ? core::Status::ok()
                       : ioError("unable to fsync AOT32 cache directory");
}

core::Status writeManifest(const std::string& path,
                           const AOT32ArtifactManifest& manifest) {
    const std::string bytes = encodeManifest(manifest);
    if (bytes.empty()) return invalid("AOT32 cache manifest identity is invalid");
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) return ioError("unable to create AOT32 cache manifest");
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    stream.flush();
    if (!stream) return ioError("unable to write complete AOT32 cache manifest");
    stream.close();
    return syncFile(path);
}

}  // namespace

core::Status AOT32ArtifactCache::key(const AOT32CacheIdentity& identity,
                                     std::string& out) {
    AOT32CacheIdentity normalized;
    auto status = normalizeIdentity(identity, normalized);
    if (!status) return status;
    out = normalized.sourceSHA256 + "-o" + std::to_string(normalized.sliceOffset) +
          "-n" + std::to_string(normalized.sliceSize) +
          "-c" + std::to_string(normalized.compilerVersion) +
          "-a" + std::to_string(normalized.executionABIVersion) +
          "-p" + hexProfile(normalized.compatibilityProfile);
    return core::Status::ok();
}

std::string AOT32ArtifactCache::manifestPath(std::string_view artifactPath) {
    return std::string(artifactPath) + ".manifest";
}

core::Status AOT32ArtifactCache::storeAtomic(
    const std::string& artifactPath,
    const AOT32Artifact& artifact,
    const AOT32ArtifactManifest& manifest) {
    auto status = AOT32Image::validate(artifact);
    if (!status) return status;
    AOT32CacheIdentity normalized;
    status = normalizeIdentity(manifest.identity, normalized);
    if (!status) return status;
    if (manifest.blockCount != artifact.blocks.size() ||
        manifest.codeSize != artifact.code.size()) {
        return invalid("AOT32 cache manifest does not describe the supplied artifact");
    }

    const std::filesystem::path finalArtifact(artifactPath);
    const std::filesystem::path directory = finalArtifact.parent_path().empty()
        ? std::filesystem::path(".") : finalArtifact.parent_path();
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    if (error) return ioError("unable to create AOT32 cache directory");

    const std::string suffix = ".tmp." + std::to_string(static_cast<long long>(::getpid()));
    const std::string artifactTemp = artifactPath + suffix;
    const std::string finalManifest = manifestPath(artifactPath);
    const std::string manifestTemp = finalManifest + suffix;
    std::filesystem::remove(artifactTemp, error);
    error.clear();
    std::filesystem::remove(manifestTemp, error);

    status = AOT32Image::write(artifactTemp, artifact);
    if (!status) return status;
    if (!(status = syncFile(artifactTemp))) {
        std::filesystem::remove(artifactTemp, error);
        return status;
    }
    if (!(status = writeManifest(manifestTemp, manifest))) {
        std::filesystem::remove(artifactTemp, error);
        std::filesystem::remove(manifestTemp, error);
        return status;
    }

    if (::rename(artifactTemp.c_str(), artifactPath.c_str()) != 0) {
        std::filesystem::remove(artifactTemp, error);
        std::filesystem::remove(manifestTemp, error);
        return ioError("unable to atomically install AOT32 artifact");
    }
    if (::rename(manifestTemp.c_str(), finalManifest.c_str()) != 0) {
        std::filesystem::remove(artifactPath, error);
        std::filesystem::remove(manifestTemp, error);
        return ioError("unable to atomically install AOT32 manifest");
    }
    return syncDirectory(directory);
}

core::Status AOT32ArtifactCache::loadValidated(
    const std::string& artifactPath,
    const AOT32CacheIdentity& expected,
    AOT32Artifact& artifact,
    AOT32ArtifactManifest* manifest) {
    artifact = {};
    AOT32ArtifactManifest parsed;
    auto status = parseManifest(manifestPath(artifactPath), parsed);
    if (!status) return status.code == core::StatusCode::NotFound
        ? status : notFound("AOT32 cache manifest is stale or malformed");
    if (!identityEqual(parsed.identity, expected)) {
        return notFound("AOT32 cache identity does not match current preparation inputs");
    }
    status = AOT32Image::read(artifactPath, artifact);
    if (!status) {
        artifact = {};
        return notFound("AOT32 cache artifact is missing or invalid");
    }
    status = AOT32Image::validate(artifact);
    if (!status || parsed.blockCount != artifact.blocks.size() ||
        parsed.codeSize != artifact.code.size()) {
        artifact = {};
        return notFound("AOT32 cache artifact does not match its manifest");
    }
    if (manifest != nullptr) *manifest = parsed;
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
