/*
 * Mosaic — sandboxed archive command builtin.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded in-process tar/tar.gz extraction for installers that cannot
 *         rely on fork/exec based gzip helpers on iOS.
 * Changelog:
 * - 2026-08-29: initial safe tar -x[z]f implementation with PAX/long-name support.
 */
#include <mosaic/process/CommandRuntime.h>
#include "CommandRuntimeInternal.h"

#include <zlib.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mosaic::process::detail {
namespace {

constexpr size_t kTarBlockSize = 512;
constexpr uint64_t kMaximumTarEntryBytes = 512ull * 1024ull * 1024ull;
constexpr uint64_t kMaximumTarExpandedBytes = 2ull * 1024ull * 1024ull * 1024ull;
constexpr size_t kMaximumTarMetadataBytes = 1024 * 1024;

class ArchiveReader {
public:
    ArchiveReader(const std::filesystem::path& path, bool gzip) : gzip_(gzip) {
        if (gzip_) gz_ = gzopen(path.c_str(), "rb");
        else file_ = std::fopen(path.c_str(), "rb");
    }

    ~ArchiveReader() {
        if (gz_ != nullptr) gzclose(gz_);
        if (file_ != nullptr) std::fclose(file_);
    }

    bool valid() const { return gzip_ ? gz_ != nullptr : file_ != nullptr; }

    bool readExact(void* destination, size_t length) {
        auto* output = static_cast<unsigned char*>(destination);
        size_t done = 0;
        while (done < length) {
            const size_t wanted = std::min<size_t>(length - done, 64 * 1024);
            int count = 0;
            if (gzip_) {
                count = gzread(gz_, output + done, static_cast<unsigned int>(wanted));
            } else {
                count = static_cast<int>(std::fread(output + done, 1, wanted, file_));
            }
            if (count <= 0) return false;
            done += static_cast<size_t>(count);
        }
        return true;
    }

    bool skip(uint64_t length) {
        std::array<unsigned char, 16 * 1024> scratch{};
        while (length != 0) {
            const size_t count = static_cast<size_t>(std::min<uint64_t>(length, scratch.size()));
            if (!readExact(scratch.data(), count)) return false;
            length -= count;
        }
        return true;
    }

private:
    bool gzip_ = false;
    gzFile gz_ = nullptr;
    std::FILE* file_ = nullptr;
};

bool zeroBlock(const std::array<unsigned char, kTarBlockSize>& block) {
    for (unsigned char value : block) if (value != 0) return false;
    return true;
}

std::optional<uint64_t> parseTarNumber(const unsigned char* data, size_t length) {
    if (length == 0 || (data[0] & 0x80) != 0) return std::nullopt;
    size_t offset = 0;
    while (offset < length && (data[offset] == ' ' || data[offset] == '\0')) ++offset;
    uint64_t value = 0;
    bool sawDigit = false;
    for (; offset < length; ++offset) {
        const unsigned char c = data[offset];
        if (c == '\0' || c == ' ') break;
        if (c < '0' || c > '7') return std::nullopt;
        sawDigit = true;
        if (value > (UINT64_MAX - static_cast<uint64_t>(c - '0')) / 8) return std::nullopt;
        value = value * 8 + static_cast<uint64_t>(c - '0');
    }
    return sawDigit ? std::optional<uint64_t>(value) : std::optional<uint64_t>(0);
}

std::string tarString(const unsigned char* data, size_t length) {
    size_t count = 0;
    while (count < length && data[count] != '\0') ++count;
    return std::string(reinterpret_cast<const char*>(data), count);
}

bool validChecksum(const std::array<unsigned char, kTarBlockSize>& block) {
    const auto expected = parseTarNumber(block.data() + 148, 8);
    if (!expected.has_value()) return false;
    uint64_t actual = 0;
    for (size_t index = 0; index < block.size(); ++index) {
        actual += index >= 148 && index < 156 ? static_cast<unsigned char>(' ') : block[index];
    }
    return actual == *expected;
}

uint64_t paddedTarBytes(uint64_t size) {
    const uint64_t remainder = size % kTarBlockSize;
    return remainder == 0 ? size : size + (kTarBlockSize - remainder);
}

std::optional<std::filesystem::path> safeRelativeTarPath(std::string_view value) {
    if (value.empty() || value.find('\0') != std::string_view::npos) return std::nullopt;
    std::filesystem::path path{std::string(value)};
    if (path.is_absolute() || path.has_root_name() || path.has_root_directory()) return std::nullopt;
    path = path.lexically_normal();
    if (path.empty() || path == ".") return std::nullopt;
    for (const auto& component : path) {
        if (component == "..") return std::nullopt;
    }
    return path;
}

bool ensureDirectoryTree(const std::filesystem::path& root,
                         const std::filesystem::path& relative,
                         std::string& error) {
    std::filesystem::path current = root;
    for (const auto& component : relative) {
        if (component == "." || component.empty()) continue;
        current /= component;
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(current, ec);
        if (!ec && std::filesystem::exists(status)) {
            if (std::filesystem::is_symlink(status) || !std::filesystem::is_directory(status)) {
                error = "archive path crosses a non-directory or symbolic link";
                return false;
            }
            continue;
        }
        ec.clear();
        if (!std::filesystem::create_directory(current, ec) && ec) {
            error = "cannot create archive directory";
            return false;
        }
    }
    return true;
}

bool safeTarget(const std::filesystem::path& root,
                const std::filesystem::path& relative,
                std::filesystem::path& target,
                std::string& error) {
    if (!ensureDirectoryTree(root, relative.parent_path(), error)) return false;
    target = (root / relative).lexically_normal();
    const auto lexicalRoot = root.lexically_normal();
    auto left = lexicalRoot.begin();
    auto right = target.begin();
    for (; left != lexicalRoot.end(); ++left, ++right) {
        if (right == target.end() || *left != *right) {
            error = "archive entry escapes extraction root";
            return false;
        }
    }
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(target, ec);
    if (!ec && std::filesystem::is_symlink(status)) {
        error = "archive entry would overwrite a symbolic link";
        return false;
    }
    return true;
}

void applyMode(const std::filesystem::path& path, uint64_t mode) {
    std::error_code ec;
    const auto permissions = static_cast<std::filesystem::perms>(mode & 0777u);
    std::filesystem::permissions(path, permissions, std::filesystem::perm_options::replace, ec);
}

bool readBody(ArchiveReader& reader, uint64_t size, std::string& output) {
    if (size > kMaximumTarMetadataBytes) return false;
    output.assign(static_cast<size_t>(size), '\0');
    return size == 0 || reader.readExact(output.data(), static_cast<size_t>(size));
}

void parsePax(std::string_view contents, std::string& path, std::string& linkPath) {
    size_t offset = 0;
    while (offset < contents.size()) {
        size_t space = contents.find(' ', offset);
        if (space == std::string_view::npos || space == offset) break;
        size_t recordLength = 0;
        for (size_t index = offset; index < space; ++index) {
            const char c = contents[index];
            if (c < '0' || c > '9') return;
            if (recordLength > (SIZE_MAX - static_cast<size_t>(c - '0')) / 10) return;
            recordLength = recordLength * 10 + static_cast<size_t>(c - '0');
        }
        if (recordLength == 0 || recordLength > contents.size() - offset) break;
        const size_t payloadStart = space + 1;
        const size_t recordEnd = offset + recordLength;
        if (payloadStart >= recordEnd) break;
        std::string_view payload = contents.substr(payloadStart, recordEnd - payloadStart);
        if (!payload.empty() && payload.back() == '\n') payload.remove_suffix(1);
        const size_t equals = payload.find('=');
        if (equals != std::string_view::npos) {
            const auto key = payload.substr(0, equals);
            const auto value = payload.substr(equals + 1);
            if (key == "path") path.assign(value);
            else if (key == "linkpath") linkPath.assign(value);
        }
        offset = recordEnd;
    }
}

struct TarOptions {
    bool extract = false;
    bool gzip = false;
    bool verbose = false;
    std::string archive;
    std::string directory;
};

std::optional<TarOptions> parseTarOptions(const std::vector<std::string>& argv,
                                          std::string& error) {
    TarOptions options;
    for (size_t index = 1; index < argv.size(); ++index) {
        const std::string& argument = argv[index];
        if (argument == "--") {
            if (++index < argv.size()) {
                error = "tar: file operands are not supported by extraction builtin";
                return std::nullopt;
            }
            break;
        }
        if (argument == "-C") {
            if (++index >= argv.size()) {
                error = "tar: -C requires a directory";
                return std::nullopt;
            }
            options.directory = argv[index];
            continue;
        }
        if (argument.empty() || argument[0] != '-') {
            error = "tar: file operands are not supported by extraction builtin";
            return std::nullopt;
        }
        if (argument.starts_with("--")) {
            error = "tar: unsupported option " + argument;
            return std::nullopt;
        }
        for (size_t flag = 1; flag < argument.size(); ++flag) {
            switch (argument[flag]) {
                case 'x': options.extract = true; break;
                case 'z': options.gzip = true; break;
                case 'v': options.verbose = true; break;
                case 'f': {
                    if (flag + 1 < argument.size()) {
                        options.archive = argument.substr(flag + 1);
                        flag = argument.size();
                    } else {
                        if (++index >= argv.size()) {
                            error = "tar: -f requires an archive";
                            return std::nullopt;
                        }
                        options.archive = argv[index];
                    }
                    break;
                }
                default:
                    error = "tar: unsupported extraction option -" + std::string(1, argument[flag]);
                    return std::nullopt;
            }
        }
    }
    if (!options.extract || options.archive.empty()) {
        error = "tar: builtin supports extraction with -xf or -xzf";
        return std::nullopt;
    }
    return options;
}

CommandResult extractTar(const CommandRuntime& runtime,
                         const TarOptions& options,
                         CommandEnvironment& environment) {
    std::string error;
    const auto archive = resolvePath(environment, options.archive, false, error);
    if (!archive.has_value()) return failure(1, "tar: " + error);
    if (options.archive == "-") return failure(kUsageError, "tar: stdin archives are not supported");

    std::filesystem::path destination;
    if (options.directory.empty()) {
        const auto normalized = normalizedEnvironment(environment, error);
        if (!normalized.has_value()) return failure(kIoError, "tar: " + error);
        destination = normalized->cwd;
    } else {
        const auto resolved = resolvePath(environment, options.directory, false, error);
        if (!resolved.has_value()) return failure(1, "tar: " + error);
        destination = *resolved;
    }
    std::error_code ec;
    destination = std::filesystem::weakly_canonical(destination, ec);
    if (ec || !std::filesystem::is_directory(destination, ec)) {
        return failure(1, "tar: extraction directory is not available");
    }

    ArchiveReader reader(*archive, options.gzip);
    if (!reader.valid()) return failure(1, "tar: cannot open archive");

    CommandResult result;
    uint64_t expanded = 0;
    std::string pendingPath;
    std::string pendingLinkPath;
    std::string gnuLongPath;
    std::string gnuLongLink;
    std::array<unsigned char, kTarBlockSize> header{};
    std::array<unsigned char, 64 * 1024> buffer{};

    for (;;) {
        if (!reader.readExact(header.data(), header.size())) {
            return failure(1, "tar: truncated archive header");
        }
        if (zeroBlock(header)) break;
        if (!validChecksum(header)) return failure(1, "tar: invalid header checksum");

        const auto sizeValue = parseTarNumber(header.data() + 124, 12);
        const auto modeValue = parseTarNumber(header.data() + 100, 8);
        if (!sizeValue.has_value() || !modeValue.has_value()) {
            return failure(1, "tar: unsupported numeric header encoding");
        }
        const uint64_t size = *sizeValue;
        if (size > kMaximumTarEntryBytes || expanded > kMaximumTarExpandedBytes - size) {
            return failure(kLimitError, "tar: expanded archive exceeds safety limit");
        }

        std::string name = tarString(header.data(), 100);
        const std::string prefix = tarString(header.data() + 345, 155);
        if (!prefix.empty()) name = prefix + "/" + name;
        std::string linkName = tarString(header.data() + 157, 100);
        const char type = static_cast<char>(header[156]);

        if (type == 'x' || type == 'g') {
            std::string metadata;
            if (!readBody(reader, size, metadata) || !reader.skip(paddedTarBytes(size) - size)) {
                return failure(1, "tar: truncated PAX metadata");
            }
            if (type == 'x') parsePax(metadata, pendingPath, pendingLinkPath);
            continue;
        }
        if (type == 'L' || type == 'K') {
            std::string metadata;
            if (!readBody(reader, size, metadata) || !reader.skip(paddedTarBytes(size) - size)) {
                return failure(1, "tar: truncated GNU long-name metadata");
            }
            while (!metadata.empty() && (metadata.back() == '\0' || metadata.back() == '\n'))
                metadata.pop_back();
            if (type == 'L') gnuLongPath = std::move(metadata);
            else gnuLongLink = std::move(metadata);
            continue;
        }

        if (!pendingPath.empty()) name = std::exchange(pendingPath, {});
        else if (!gnuLongPath.empty()) name = std::exchange(gnuLongPath, {});
        if (!pendingLinkPath.empty()) linkName = std::exchange(pendingLinkPath, {});
        else if (!gnuLongLink.empty()) linkName = std::exchange(gnuLongLink, {});

        const auto relative = safeRelativeTarPath(name);
        if (!relative.has_value()) return failure(1, "tar: unsafe archive path");
        std::filesystem::path target;
        if (!safeTarget(destination, *relative, target, error)) {
            return failure(1, "tar: " + error);
        }

        if (type == '5') {
            if (!ensureDirectoryTree(destination, *relative, error)) return failure(1, "tar: " + error);
            applyMode(target, *modeValue);
            if (size != 0 && !reader.skip(paddedTarBytes(size))) return failure(1, "tar: truncated directory entry");
        } else if (type == '2') {
            const auto linkRelative = safeRelativeTarPath(linkName);
            if (!linkRelative.has_value()) return failure(1, "tar: unsafe symbolic-link target");
            const auto resolvedLink = (relative->parent_path() / *linkRelative).lexically_normal();
            for (const auto& component : resolvedLink) {
                if (component == "..") return failure(1, "tar: symbolic link escapes extraction root");
            }
            std::filesystem::remove(target, ec);
            ec.clear();
            std::filesystem::create_symlink(std::filesystem::path(linkName), target, ec);
            if (ec) return failure(1, "tar: cannot create symbolic link");
            if (size != 0 && !reader.skip(paddedTarBytes(size))) return failure(1, "tar: truncated symbolic-link entry");
        } else if (type == '1') {
            const auto sourceRelative = safeRelativeTarPath(linkName);
            if (!sourceRelative.has_value()) return failure(1, "tar: unsafe hard-link target");
            std::filesystem::path source;
            if (!safeTarget(destination, *sourceRelative, source, error)) return failure(1, "tar: " + error);
            const auto sourceStatus = std::filesystem::symlink_status(source, ec);
            if (ec || !std::filesystem::is_regular_file(sourceStatus)) {
                return failure(1, "tar: hard-link source is not a regular extracted file");
            }
            std::filesystem::remove(target, ec);
            ec.clear();
            std::filesystem::create_hard_link(source, target, ec);
            if (ec) return failure(1, "tar: cannot create hard link");
            if (size != 0 && !reader.skip(paddedTarBytes(size))) return failure(1, "tar: truncated hard-link entry");
        } else if (type == '\0' || type == '0' || type == '7') {
            const auto existing = std::filesystem::symlink_status(target, ec);
            if (!ec && std::filesystem::exists(existing) && !std::filesystem::is_regular_file(existing)) {
                return failure(1, "tar: refusing to overwrite non-regular entry");
            }
            std::FILE* output = std::fopen(target.c_str(), "wb");
            if (output == nullptr) return failure(1, "tar: cannot create output file");
            uint64_t remaining = size;
            bool writeFailed = false;
            while (remaining != 0) {
                const size_t count = static_cast<size_t>(std::min<uint64_t>(remaining, buffer.size()));
                if (!reader.readExact(buffer.data(), count) ||
                    std::fwrite(buffer.data(), 1, count, output) != count) {
                    writeFailed = true;
                    break;
                }
                remaining -= count;
            }
            if (std::fclose(output) != 0) writeFailed = true;
            if (writeFailed) return failure(1, "tar: truncated archive or output write failed");
            if (!reader.skip(paddedTarBytes(size) - size)) return failure(1, "tar: truncated file padding");
            applyMode(target, *modeValue);
            expanded += size;
        } else {
            if (!reader.skip(paddedTarBytes(size))) return failure(1, "tar: truncated unsupported entry");
        }

        if (options.verbose) {
            appendBounded(result.stdoutText, name + "\n", runtime.limits().maxOutputBytes,
                          result.outputTruncated);
        }
    }
    if (result.outputTruncated) result.exitCode = kLimitError;
    return result;
}

}  // namespace

std::optional<CommandResult> runArchiveBuiltin(const CommandRuntime& runtime,
                                               const std::vector<std::string>& argv,
                                               CommandEnvironment& environment,
                                               std::string_view standardInput,
                                               const std::string& name) {
    if (name != "tar") return std::nullopt;
    if (!standardInput.empty()) {
        // Only claim invocations that this bounded implementation can perform.
        // Other tar modes remain available to a registered provider.
        return std::nullopt;
    }
    std::string error;
    const auto options = parseTarOptions(argv, error);
    if (!options.has_value()) {
        const bool extractionRequested = std::any_of(argv.begin() + 1, argv.end(), [](const auto& arg) {
            return arg.size() > 1 && arg[0] == '-' && arg.find('x', 1) != std::string::npos;
        });
        return extractionRequested ? std::optional<CommandResult>(failure(kUsageError, error)) : std::nullopt;
    }
    return extractTar(runtime, *options, environment);
}

}  // namespace mosaic::process::detail
