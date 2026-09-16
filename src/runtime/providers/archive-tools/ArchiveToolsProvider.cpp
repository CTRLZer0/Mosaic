/*
 * Mosaic — archive-tools runtime provider.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Updateable tar/unzip/gzip/gunzip commands backed by libarchive/zlib.
 *         Archive extraction rejects absolute paths and parent traversal.
 * Changelog:
 * - 2026-08-29 — harden C++ path construction during archive validation.
 * - 2026-08-29 — initial provider.
 */
#include <mosaic/runtime/RuntimeProviderABI.h>
#include "../common/MosaicProviderStdio.h"

#include <archive.h>
#include <archive_entry.h>
#include <zlib.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <vector>

#ifndef MOSAIC_ARCHIVE_TOOLS_VERSION
#define MOSAIC_ARCHIVE_TOOLS_VERSION "0.0.0"
#endif

namespace {
using namespace mosaic::runtime::provider;
namespace fs = std::filesystem;
std::atomic<InvocationState*> activeInvocation{nullptr};

fs::path invocationPath(const fs::path& path) {
    const char* rootValue = getenv("MOSAIC_CLI_ROOT");
    if (!path.is_absolute() || rootValue == nullptr || *rootValue == '\0') return path;
    const fs::path root = fs::path(rootValue).lexically_normal();
    const fs::path normalized = path.lexically_normal();
    const auto relative = normalized.lexically_relative(root);
    if (!relative.empty() && *relative.begin() != "..") return normalized;
    return root / normalized.relative_path();
}

class ExtractionDirectory {
public:
    explicit ExtractionDirectory(const fs::path& destination) {
        saved_ = open(".", O_RDONLY | O_DIRECTORY);
        if (saved_ >= 0) ready = chdir(destination.c_str()) == 0;
    }
    ~ExtractionDirectory() { if (saved_ >= 0) { fchdir(saved_); close(saved_); } }
    bool ready = false;
private:
    int saved_ = -1;
};

bool safeArchivePath(std::string_view path) {
    if (path.empty() || path.front() == '/') return false;
    fs::path parsed{std::string(path)};
    for (const auto& component : parsed) {
        if (component == "..") return false;
    }
    return true;
}

int copyArchiveData(struct archive* input, struct archive* output) {
    const void* block = nullptr;
    size_t size = 0;
    la_int64_t offset = 0;
    for (;;) {
        const int status = archive_read_data_block(input, &block, &size, &offset);
        if (status == ARCHIVE_EOF) return ARCHIVE_OK;
        if (status < ARCHIVE_OK) return status;
        const int writeStatus = archive_write_data_block(output, block, size, offset);
        if (writeStatus < ARCHIVE_OK) return writeStatus;
    }
}

int extractArchive(const std::string& archivePath,
                   const fs::path& destination,
                   bool listOnly) {
    struct archive* input = archive_read_new();
    if (input == nullptr) return 2;
    archive_read_support_filter_all(input);
    archive_read_support_format_all(input);
    const fs::path sourcePath = invocationPath(archivePath);
    if (archive_read_open_filename(input, sourcePath.c_str(), 64 * 1024) != ARCHIVE_OK) {
        std::fprintf(stderr, "archive: %s\n", archive_error_string(input));
        archive_read_free(input);
        return 2;
    }

    // libarchive's secure writer expects relative entry names. Select the
    // destination directory without weakening its absolute/traversal checks.
    ExtractionDirectory directory(listOnly ? fs::path(".") : invocationPath(destination));
    if (!directory.ready) {
        std::fprintf(stderr, "archive: cannot open destination directory\n");
        archive_read_free(input);
        return 2;
    }

    struct archive* output = nullptr;
    if (!listOnly) {
        output = archive_write_disk_new();
        archive_write_disk_set_options(output,
            ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_PERM |
            ARCHIVE_EXTRACT_SECURE_NODOTDOT | ARCHIVE_EXTRACT_SECURE_NOABSOLUTEPATHS |
            ARCHIVE_EXTRACT_SECURE_SYMLINKS);
        archive_write_disk_set_standard_lookup(output);
    }

    int result = 0;
    struct archive_entry* entry = nullptr;
    int readStatus = ARCHIVE_OK;
    while ((readStatus = archive_read_next_header(input, &entry)) == ARCHIVE_OK) {
        const char* rawPath = archive_entry_pathname(entry);
        if (rawPath == nullptr || !safeArchivePath(rawPath)) {
            std::fprintf(stderr, "archive: unsafe entry rejected: %s\n",
                         rawPath != nullptr ? rawPath : "<null>");
            result = 2;
            break;
        }
        const char* symbolic = archive_entry_symlink(entry);
        const char* hard = archive_entry_hardlink(entry);
        if ((symbolic != nullptr && (fs::path(symbolic).is_absolute() ||
                !safeArchivePath((fs::path(rawPath).parent_path() / symbolic).lexically_normal().string()))) ||
            (hard != nullptr && !safeArchivePath(hard))) {
            std::fprintf(stderr, "archive: unsafe link rejected\n");
            result = 2;
            break;
        }
        if (listOnly) {
            std::printf("%s\n", rawPath);
            archive_read_data_skip(input);
            continue;
        }

        const fs::path outputPath(rawPath);
        const std::string outputString = outputPath.lexically_normal().string();
        archive_entry_set_pathname(entry, outputString.c_str());
        int status = archive_write_header(output, entry);
        if (status < ARCHIVE_WARN) {
            std::fprintf(stderr, "archive: %s\n", archive_error_string(output));
            result = 2;
            break;
        }
        if (archive_entry_size(entry) > 0) {
            status = copyArchiveData(input, output);
            if (status < ARCHIVE_WARN) {
                std::fprintf(stderr, "archive: extraction failed\n");
                result = 2;
                break;
            }
        }
        archive_write_finish_entry(output);
    }

    if (readStatus != ARCHIVE_EOF && result == 0) {
        std::fprintf(stderr, "archive: invalid or truncated input\n");
        result = 2;
    }

    if (output != nullptr) archive_write_free(output);
    archive_read_close(input);
    archive_read_free(input);
    return result;
}

int runTar(const std::vector<std::string>& argv) {
    bool extract = false;
    bool list = false;
    std::string archivePath;
    fs::path destination = ".";
    for (size_t index = 1; index < argv.size(); ++index) {
        std::string arg = argv[index];
        if (arg == "-C") {
            if (++index >= argv.size()) return 2;
            destination = argv[index];
            continue;
        }
        if (!arg.empty() && arg.front() == '-') arg.erase(arg.begin());
        if (arg.find('x') != std::string::npos) extract = true;
        if (arg.find('t') != std::string::npos) list = true;
        const auto f = arg.find('f');
        if (f != std::string::npos) {
            if (index + 1 >= argv.size()) return 2;
            archivePath = argv[++index];
            continue;
        }
        if (!arg.empty() && arg.front() != '-' && archivePath.empty() &&
            arg.find_first_of("xtzvf") == std::string::npos) archivePath = arg;
    }
    if ((!extract && !list) || archivePath.empty()) {
        std::fprintf(stderr, "tar: Mosaic archive-tools currently supports extraction/listing\n");
        return 2;
    }
    return extractArchive(archivePath, destination, list);
}

int runUnzip(const std::vector<std::string>& argv) {
    if (argv.size() < 2) return 2;
    std::string archivePath;
    fs::path destination = ".";
    bool list = false;
    for (size_t index = 1; index < argv.size(); ++index) {
        if (argv[index] == "-d") {
            if (++index >= argv.size()) return 2;
            destination = argv[index];
        } else if (argv[index] == "-l") {
            list = true;
        } else if (!argv[index].empty() && argv[index][0] == '-') {
            if (argv[index] != "-q" && argv[index] != "-o") return 2;
        } else if (archivePath.empty()) {
            archivePath = argv[index];
        }
    }
    if (archivePath.empty()) return 2;
    return extractArchive(archivePath, destination, list);
}

int runGzip(const std::vector<std::string>& argv, bool forceDecompress) {
    bool decompress = forceDecompress;
    bool toStdout = false;
    std::string path;
    for (size_t index = 1; index < argv.size(); ++index) {
        if (argv[index] == "-d") decompress = true;
        else if (argv[index] == "-c") toStdout = true;
        else if (argv[index] == "-f" || argv[index] == "-k") {}
        else if (!argv[index].empty() && argv[index][0] == '-') return 2;
        else path = argv[index];
    }
    if (path.empty()) return 2;
    path = invocationPath(path).string();

    if (decompress) {
        gzFile input = gzopen(path.c_str(), "rb");
        if (input == nullptr) return 1;
        const std::string outputPath = path.ends_with(".gz")
            ? path.substr(0, path.size() - 3) : path + ".out";
        FILE* output = toStdout ? stdout : std::fopen(outputPath.c_str(), "wb");
        if (output == nullptr) { gzclose(input); return 1; }
        char buffer[64 * 1024];
        int count = 0;
        while ((count = gzread(input, buffer, sizeof(buffer))) > 0) {
            if (std::fwrite(buffer, 1, static_cast<size_t>(count), output) != static_cast<size_t>(count)) {
                if (!toStdout) std::fclose(output);
                gzclose(input);
                return 1;
            }
        }
        if (!toStdout) std::fclose(output);
        const int status = gzclose(input);
        return count < 0 || status != Z_OK ? 1 : 0;
    }

    std::ifstream input(path, std::ios::binary);
    if (!input) return 1;
    const std::string outputPath = path + ".gz";
    gzFile output = gzopen(outputPath.c_str(), "wb9");
    if (output == nullptr) return 1;
    char buffer[64 * 1024];
    while (input) {
        input.read(buffer, sizeof(buffer));
        const auto count = input.gcount();
        if (count > 0 && gzwrite(output, buffer, static_cast<unsigned>(count)) != count) {
            gzclose(output);
            return 1;
        }
    }
    return gzclose(output) == Z_OK ? 0 : 1;
}

int runArchiveTools(const MosaicRuntimeRequestV1* request,
                    const MosaicRuntimeHostV1* host) {
    ValidatedRequest validated;
    if (!validHostABI(host) || !validateRequest(request, validated)) return 126;
    InvocationState state;
    InvocationState* expected = nullptr;
    if (!activeInvocation.compare_exchange_strong(expected, &state)) return 125;
    host->set_invocation_context(host->context, &state);
    if (!applyEnvironment(validated)) {
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 126;
    }
    StdioBridge stdio(host);
    if (!stdio.start(&state)) {
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 126;
    }
    std::vector<std::string> storage;
    mutableArgv(validated, storage);
    const std::string command = fs::path(storage.front()).filename().string();
    int result = 127;
    if (command == "tar") result = runTar(storage);
    else if (command == "unzip") result = runUnzip(storage);
    else if (command == "gzip") result = runGzip(storage, false);
    else if (command == "gunzip") result = runGzip(storage, true);
    stdio.stop();
    host->set_invocation_context(host->context, nullptr);
    activeInvocation.store(nullptr);
    return result;
}

void stopArchiveTools(void* context) {
    auto* state = static_cast<InvocationState*>(context);
    if (state != nullptr) state->stopRequested.store(true);
}

const MosaicRuntimeProviderV1 provider{
    MOSAIC_RUNTIME_PROVIDER_ABI_V1,
    "org.mosaic.runtime.archive-tools",
    MOSAIC_ARCHIVE_TOOLS_VERSION,
    (1ull << 0) | (1ull << 2),
    runArchiveTools,
    stopArchiveTools,
};
}  // namespace

extern "C" const MosaicRuntimeProviderV1* mosaic_runtime_provider_v1(void) {
    return &provider;
}
