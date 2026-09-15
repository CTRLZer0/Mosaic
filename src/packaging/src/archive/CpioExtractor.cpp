/*
 * Mosaic — traversal-safe newc/crc CPIO extractor.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include "ArchiveInternal.h"

#include <mosaic/vfs/WindowsPathCodec.h>

#include <array>
#include <charconv>
#include <cstring>
#include <map>
#include <system_error>
#include <tuple>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace mosaic::packaging::archive::detail {
namespace {

constexpr std::size_t kNewcHeaderBytes = 110;
constexpr std::size_t kOdcHeaderBytes = 76;
constexpr std::uint32_t kTypeMask = 0170000u;
constexpr std::uint32_t kDirectory = 0040000u;
constexpr std::uint32_t kRegular = 0100000u;
constexpr std::uint32_t kSymlink = 0120000u;
constexpr std::uint64_t kMaxNameBytes = 1024ull * 1024ull;
constexpr std::uint64_t kMaxSymlinkBytes = 64ull * 1024ull;
[[nodiscard]] bool parseHex8(const std::byte* bytes, std::uint32_t& value) {
    char text[8];
    for (std::size_t index = 0; index < 8; ++index)
        text[index] = static_cast<char>(std::to_integer<unsigned char>(bytes[index]));
    const auto result = std::from_chars(text, text + 8, value, 16);
    return result.ec == std::errc{} && result.ptr == text + 8;
}

[[nodiscard]] bool parseOctal(std::span<const std::byte> bytes, std::uint64_t& value) {
    std::string text;
    text.reserve(bytes.size());
    for (const auto byte : bytes)
        text.push_back(static_cast<char>(std::to_integer<unsigned char>(byte)));
    while (!text.empty() && (text.back() == '\0' || text.back() == ' ')) text.pop_back();
    if (text.empty()) { value = 0; return true; }
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value, 8);
    return result.ec == std::errc{} && result.ptr == text.data() + text.size();
}

struct CpioHeader {
    std::uint32_t inode = 0;
    std::uint32_t mode = 0;
    std::uint32_t links = 0;
    std::uint32_t deviceMajor = 0;
    std::uint32_t deviceMinor = 0;
    std::uint64_t fileSize = 0;
    std::uint64_t nameSize = 0;
    std::uint64_t headerBytes = 0;
    bool padded = false;
};

[[nodiscard]] Status skip(SequentialReader& input, std::uint64_t bytes) {
    std::array<std::byte, 64 * 1024> buffer{};
    while (bytes > 0) {
        const auto amount = static_cast<std::size_t>(
            std::min<std::uint64_t>(bytes, buffer.size()));
        auto status = input.readExact(std::span<std::byte>(buffer).first(amount));
        if (!status) return status;
        bytes -= amount;
    }
    return Status::ok();
}

[[nodiscard]] Status skipPadding(SequentialReader& input, std::uint64_t offset) {
    const auto padding = (4ull - (offset & 3ull)) & 3ull;
    return skip(input, padding);
}

[[nodiscard]] Status readCpioHeader(SequentialReader& input, CpioHeader& parsed) {
    std::array<std::byte, 6> magic{};
    auto status = input.readExact(magic);
    if (!status) return fail(ErrorCode::Corrupt, "truncated CPIO header");
    const auto* signature = reinterpret_cast<const char*>(magic.data());
    if (std::memcmp(signature, "070701", 6) == 0 ||
        std::memcmp(signature, "070702", 6) == 0) {
        std::array<std::byte, kNewcHeaderBytes - 6> body{};
        status = input.readExact(body);
        if (!status) return fail(ErrorCode::Corrupt, "truncated newc CPIO header");
        std::uint32_t fields[13]{};
        for (std::size_t index = 0; index < 13; ++index) {
            if (!parseHex8(body.data() + index * 8, fields[index]))
                return fail(ErrorCode::Corrupt, "invalid hexadecimal CPIO field");
        }
        parsed = {fields[0], fields[1], fields[4], fields[7], fields[8],
                  fields[6], fields[11], kNewcHeaderBytes, true};
        return Status::ok();
    }

    if (std::memcmp(signature, "070707", 6) == 0) {
        std::array<std::byte, kOdcHeaderBytes - 6> body{};
        status = input.readExact(body);
        if (!status) return fail(ErrorCode::Corrupt, "truncated odc CPIO header");
        std::uint64_t dev = 0, inode = 0, mode = 0, links = 0, nameSize = 0, fileSize = 0;
        if (!parseOctal(std::span<const std::byte>(body).subspan(0, 6), dev) ||
            !parseOctal(std::span<const std::byte>(body).subspan(6, 6), inode) ||
            !parseOctal(std::span<const std::byte>(body).subspan(12, 6), mode) ||
            !parseOctal(std::span<const std::byte>(body).subspan(30, 6), links) ||
            !parseOctal(std::span<const std::byte>(body).subspan(53, 6), nameSize) ||
            !parseOctal(std::span<const std::byte>(body).subspan(59, 11), fileSize))
            return fail(ErrorCode::Corrupt, "invalid octal odc CPIO field");
        const auto max32 = std::numeric_limits<std::uint32_t>::max();
        if (dev > max32 || inode > max32 || mode > max32 || links > max32)
            return fail(ErrorCode::Bounds, "odc CPIO integer exceeds supported range");
        parsed = {static_cast<std::uint32_t>(inode), static_cast<std::uint32_t>(mode),
                  static_cast<std::uint32_t>(links), static_cast<std::uint32_t>(dev), 0,
                  fileSize, nameSize, kOdcHeaderBytes, false};
        return Status::ok();
    }
    return fail(ErrorCode::Corrupt, "invalid CPIO magic");
}
#ifndef _WIN32
void applyPermissions(const std::filesystem::path& path, std::uint32_t mode) {
    std::error_code ignored;
    std::filesystem::permissions(path,
        static_cast<std::filesystem::perms>(mode & 07777u),
        std::filesystem::perm_options::replace, ignored);
}
#else
void applyPermissions(const std::filesystem::path&, std::uint32_t) {}
#endif

[[nodiscard]] bool createArchiveSymlink(const std::filesystem::path& destination,
                                        std::string_view target,
                                        std::error_code& error) {
#ifdef _WIN32
    const auto encodedTarget = mosaic::vfs::encodeDarwinRelativePathForWindows(target);
    if (!encodedTarget) {
        error = std::make_error_code(std::errc::invalid_argument);
        return false;
    }
    std::u8string targetUtf8;
    targetUtf8.reserve(encodedTarget->size());
    for (const unsigned char byte : *encodedTarget)
        targetUtf8.push_back(static_cast<char8_t>(byte));
    const auto targetPath = std::filesystem::path(targetUtf8);
#else
    const auto targetPath = std::filesystem::path(target);
#endif
#ifdef _WIN32
    const auto resolved = (destination.parent_path() / targetPath).lexically_normal();
    const bool directory = std::filesystem::is_directory(resolved, error);
    error.clear();
    DWORD flags = directory ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
    flags |= SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
    if (CreateSymbolicLinkW(destination.c_str(), targetPath.c_str(), flags)) return true;
    const auto firstError = GetLastError();
    if (firstError == ERROR_INVALID_PARAMETER) {
        flags &= ~SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
        if (CreateSymbolicLinkW(destination.c_str(), targetPath.c_str(), flags)) return true;
    }
    error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
    return false;
#else
    std::filesystem::create_symlink(targetPath, destination, error);
    return !error;
#endif
}

struct LinkKey {
    std::uint32_t inode = 0;
    std::uint32_t deviceMajor = 0;
    std::uint32_t deviceMinor = 0;
    auto operator<=>(const LinkKey&) const = default;
};

struct DeferredHardlink {
    std::filesystem::path destination;
    LinkKey key;
    std::uint32_t mode = 0;
};

struct DeferredSymlink {
    std::filesystem::path destination;
    std::string archivePath;
    std::string target;
};

[[nodiscard]] bool isApplicationBundle(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::is_directory(path, error) || error) return false;
    const auto contents = path / "Contents";
    return std::filesystem::is_regular_file(contents / "Info.plist", error) && !error &&
           std::filesystem::is_directory(contents / "MacOS", error) && !error;
}
void collectApplicationBundles(const std::filesystem::path& root,
                               ExtractReport& report) {
    std::error_code error;
    std::filesystem::recursive_directory_iterator iterator(
        root, std::filesystem::directory_options::skip_permission_denied, error);
    const std::filesystem::recursive_directory_iterator end;
    while (!error && iterator != end) {
        const auto path = iterator->path();
        if (path.extension() == ".app" && isApplicationBundle(path)) {
            report.applicationBundles.push_back(path);
            iterator.disable_recursion_pending();
        }
        iterator.increment(error);
    }
}

} // namespace

Status extractCpio(SequentialReader& input,
                   const std::filesystem::path& destination,
                   const ExtractOptions& options,
                   ExtractReport& report) {
    std::error_code error;
    auto destinationState = std::filesystem::symlink_status(destination, error);
    if (error && error != std::errc::no_such_file_or_directory)
        return fail(ErrorCode::Io, "cannot inspect CPIO destination");
    error.clear();
    if (std::filesystem::exists(destinationState)) {
        if (std::filesystem::is_symlink(destinationState) ||
            !std::filesystem::is_directory(destinationState))
            return fail(ErrorCode::Io, "CPIO destination must be a real directory");
        if (!std::filesystem::is_empty(destination, error) || error)
            return fail(ErrorCode::Io, "CPIO destination must be empty");
    } else {
        if (!std::filesystem::create_directories(destination, error) || error)
            return fail(ErrorCode::Io, "cannot create CPIO destination");
        destinationState = std::filesystem::symlink_status(destination, error);
        if (error || std::filesystem::is_symlink(destinationState) ||
            !std::filesystem::is_directory(destinationState))
            return fail(ErrorCode::Io, "CPIO destination root is unsafe");
    }

    std::vector<DeferredSymlink> symlinks;
    std::vector<DeferredHardlink> hardlinks;
    std::vector<std::pair<std::filesystem::path, std::uint32_t>> directories;
    std::map<LinkKey, std::filesystem::path> hardlinkSources;
    std::uint64_t logicalOffset = 0;
    std::uint64_t entries = 0;

    for (;;) {
        if (++entries > options.maxEntries)
            return fail(ErrorCode::LimitExceeded, "CPIO entry count exceeds configured limit");
        CpioHeader header;
        auto status = readCpioHeader(input, header);
        if (!status) return status;
        logicalOffset += header.headerBytes;
        const auto inode = header.inode;
        const auto mode = header.mode;
        const auto links = header.links;
        const auto deviceMajor = header.deviceMajor;
        const auto deviceMinor = header.deviceMinor;
        const auto fileSize = header.fileSize;
        const auto nameSize = header.nameSize;
        if (nameSize == 0 || nameSize > kMaxNameBytes ||
            fileSize > options.maxFileBytes)
            return fail(ErrorCode::LimitExceeded, "CPIO entry size exceeds configured limit");

        std::vector<std::byte> nameBytes(static_cast<std::size_t>(nameSize));
        status = input.readExact(nameBytes);
        if (!status || nameBytes.back() != std::byte{0})
            return fail(ErrorCode::Corrupt, "truncated or unterminated CPIO path");
        logicalOffset += nameSize;
        std::string rawName(reinterpret_cast<const char*>(nameBytes.data()), nameBytes.size() - 1);
        if (header.padded) {
            status = skipPadding(input, logicalOffset);
            if (!status) return fail(ErrorCode::Corrupt, "truncated CPIO name padding");
            logicalOffset = (logicalOffset + 3ull) & ~3ull;
        }
        if (rawName == "TRAILER!!!") break;
        if (rawName == "." || rawName == "./") {
            status = skip(input, fileSize);
            if (!status) return status;
            logicalOffset += fileSize;
            if (header.padded) {
                status = skipPadding(input, logicalOffset);
                if (!status) return fail(ErrorCode::Corrupt, "truncated CPIO root-entry padding");
                logicalOffset = (logicalOffset + 3ull) & ~3ull;
            }
            continue;
        }

        std::vector<std::string> components;
        if (!isSafeRelativeArchivePath(rawName, components))
            return fail(ErrorCode::Corrupt, "CPIO contains an unsafe path");
        const auto output = appendComponents(destination, components);
        const auto parent = output.parent_path();
        std::filesystem::create_directories(parent, error);
        if (error) return fail(ErrorCode::Io, "cannot create CPIO parent directory '" +
                               parent.string() + "': " + error.message());

        const auto type = mode & kTypeMask;
        if (type == kDirectory) {
            std::filesystem::create_directories(output, error);
            if (error) return fail(ErrorCode::Io, "cannot create CPIO directory '" +
                                   output.string() + "': " + error.message());
            directories.emplace_back(output, mode);
            ++report.directories;
            if (fileSize > 0) {
                status = skip(input, fileSize);
                if (!status) return status;
            }
        } else if (type == kRegular) {
            const LinkKey linkKey{inode, deviceMajor, deviceMinor};
            if (links > 1 && fileSize == 0) {
                hardlinks.push_back({output, linkKey, mode});
            } else {
                if (fileSize > options.maxOutputBytes -
                    std::min(options.maxOutputBytes, report.bytesWritten))
                    return fail(ErrorCode::LimitExceeded, "CPIO output exceeds configured limit");
                std::ofstream file(output, std::ios::binary | std::ios::trunc);
                if (!file) return fail(ErrorCode::Io, "cannot create CPIO regular file");
                std::array<std::byte, 256 * 1024> buffer{};
                std::uint64_t remaining = fileSize;
                while (remaining > 0) {
                    const auto amount = static_cast<std::size_t>(
                        std::min<std::uint64_t>(remaining, buffer.size()));
                    status = input.readExact(std::span<std::byte>(buffer).first(amount));
                    if (!status) return fail(ErrorCode::Corrupt, "truncated CPIO file data");
                    file.write(reinterpret_cast<const char*>(buffer.data()),
                               static_cast<std::streamsize>(amount));
                    if (!file) return fail(ErrorCode::Io, "failed writing CPIO file");
                    remaining -= amount;
                }
                file.close();
                if (!file) return fail(ErrorCode::Io, "failed closing CPIO file");
                report.bytesWritten += fileSize;
                ++report.files;
                applyPermissions(output, mode);
                if (links > 1) hardlinkSources[linkKey] = output;
            }
        } else if (type == kSymlink) {
            if (fileSize > kMaxSymlinkBytes)
                return fail(ErrorCode::LimitExceeded, "CPIO symlink target exceeds limit");
            std::vector<std::byte> targetBytes(static_cast<std::size_t>(fileSize));
            status = input.readExact(targetBytes);
            if (!status) return fail(ErrorCode::Corrupt, "truncated CPIO symlink target");
            std::string target(reinterpret_cast<const char*>(targetBytes.data()), targetBytes.size());
            if (!symlinkTargetStaysInside(rawName, target))
                return fail(ErrorCode::Corrupt, "CPIO symlink escapes extraction root");
            symlinks.push_back({output, rawName, std::move(target)});
        } else {
            status = skip(input, fileSize);
            if (!status) return status;
        }
        logicalOffset += fileSize;
        if (header.padded) {
            status = skipPadding(input, logicalOffset);
            if (!status) return fail(ErrorCode::Corrupt, "truncated CPIO data padding");
            logicalOffset = (logicalOffset + 3ull) & ~3ull;
        }
    }

    for (const auto& link : hardlinks) {
        const auto source = hardlinkSources.find(link.key);
        if (source == hardlinkSources.end())
            return fail(ErrorCode::Corrupt, "CPIO hardlink has no materialized source");
        std::filesystem::remove(link.destination, error);
        error.clear();
        std::filesystem::create_hard_link(source->second, link.destination, error);
        if (error) return fail(ErrorCode::Io, "cannot create CPIO hardlink");
        applyPermissions(link.destination, link.mode);
        ++report.hardlinks;
    }

    for (const auto& link : symlinks) {
        std::filesystem::remove(link.destination, error);
        error.clear();
        if (!createArchiveSymlink(link.destination, link.target, error))
            return fail(ErrorCode::Io, "cannot create CPIO symlink: " + error.message());
        ++report.symlinks;
    }
    for (auto iterator = directories.rbegin(); iterator != directories.rend(); ++iterator)
        applyPermissions(iterator->first, iterator->second);

    collectApplicationBundles(appendComponents(destination, {}), report);
    return Status::ok();
}

} // namespace mosaic::packaging::archive::detail
