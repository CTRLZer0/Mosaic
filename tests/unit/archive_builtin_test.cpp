/*
 * Mosaic — archive builtin integration tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/CommandRuntime.h>

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace mosaic::process;

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "archive builtin test failed: " << message << '\n';
        std::abort();
    }
}

void putOctal(std::array<unsigned char, 512>& header,
              size_t offset, size_t length, uint64_t value) {
    std::string text(length, '\0');
    std::snprintf(text.data(), text.size(), "%0*llo",
                  static_cast<int>(length - 1),
                  static_cast<unsigned long long>(value));
    std::copy(text.begin(), text.end(), header.begin() + static_cast<std::ptrdiff_t>(offset));
}

std::array<unsigned char, 512> tarHeader(std::string name, uint64_t size,
                                         char type, std::string link = {},
                                         uint64_t mode = 0644) {
    std::array<unsigned char, 512> header{};
    require(name.size() < 100, "test name fits tar header");
    std::copy(name.begin(), name.end(), header.begin());
    putOctal(header, 100, 8, mode);
    putOctal(header, 108, 8, 0);
    putOctal(header, 116, 8, 0);
    putOctal(header, 124, 12, size);
    putOctal(header, 136, 12, 0);
    std::fill(header.begin() + 148, header.begin() + 156, static_cast<unsigned char>(' '));
    header[156] = static_cast<unsigned char>(type);
    require(link.size() < 100, "test link fits tar header");
    std::copy(link.begin(), link.end(), header.begin() + 157);
    const char magic[] = "ustar";
    std::copy(magic, magic + 5, header.begin() + 257);
    header[262] = '\0';
    header[263] = '0';
    header[264] = '0';

    uint64_t checksum = 0;
    for (unsigned char byte : header) checksum += byte;
    char value[8]{};
    std::snprintf(value, sizeof(value), "%06llo",
                  static_cast<unsigned long long>(checksum));
    std::copy(value, value + 6, header.begin() + 148);
    header[154] = '\0';
    header[155] = ' ';
    return header;
}

void appendEntry(std::vector<unsigned char>& tar, std::string name,
                 std::string contents, uint64_t mode = 0644) {
    const auto header = tarHeader(std::move(name), contents.size(), '0', {}, mode);
    tar.insert(tar.end(), header.begin(), header.end());
    tar.insert(tar.end(), contents.begin(), contents.end());
    while (tar.size() % 512 != 0) tar.push_back(0);
}

void appendSymlink(std::vector<unsigned char>& tar, std::string name,
                   std::string target) {
    const auto header = tarHeader(std::move(name), 0, '2', std::move(target), 0777);
    tar.insert(tar.end(), header.begin(), header.end());
}

void finishTar(std::vector<unsigned char>& tar) {
    tar.resize(tar.size() + 1024, 0);
}

void writeGzip(const fs::path& path, const std::vector<unsigned char>& data) {
    gzFile file = gzopen(path.c_str(), "wb9");
    require(file != nullptr, "open gzip output");
    size_t offset = 0;
    while (offset < data.size()) {
        const unsigned int count = static_cast<unsigned int>(
            std::min<size_t>(data.size() - offset, 64 * 1024));
        require(gzwrite(file, data.data() + offset, count) == static_cast<int>(count),
                "write gzip output");
        offset += count;
    }
    require(gzclose(file) == Z_OK, "close gzip output");
}

}  // namespace

int main() {
    const fs::path root = fs::temp_directory_path() / "mosaic-archive-builtin-test";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "stage", ec);
    require(!ec, "create test sandbox");

    std::vector<unsigned char> tar;
    appendEntry(tar, "bin/codex", "codex-test\n", 0755);
    appendSymlink(tar, "codex", "bin/codex");
    finishTar(tar);
    writeGzip(root / "package.tar.gz", tar);

    CommandEnvironment environment;
    environment.root = root;
    environment.cwd = root;
    environment.variables = {{"HOME", "/"}, {"PWD", "/"}, {"PATH", "/bin"}};
    CommandRuntime runtime;

    auto result = runtime.runArgv(
        {"tar", "-xzf", "/package.tar.gz", "-C", "/stage"}, environment);
    require(result.exitCode == 0, "extract tar.gz without child process");
    std::ifstream extracted(root / "stage/bin/codex");
    std::string contents((std::istreambuf_iterator<char>(extracted)),
                         std::istreambuf_iterator<char>());
    require(contents == "codex-test\n", "preserve regular file bytes");
    const auto permissions = fs::status(root / "stage/bin/codex", ec).permissions();
    require(!ec && (permissions & fs::perms::owner_exec) != fs::perms::none,
            "preserve executable mode");
    require(fs::is_symlink(fs::symlink_status(root / "stage/codex", ec)) && !ec,
            "extract safe relative symbolic link");

    std::vector<unsigned char> hostile;
    appendEntry(hostile, "../escape", "nope", 0644);
    finishTar(hostile);
    writeGzip(root / "hostile.tar.gz", hostile);
    result = runtime.runArgv(
        {"tar", "-xzf", "/hostile.tar.gz", "-C", "/stage"}, environment);
    require(result.exitCode != 0, "reject parent traversal");
    require(!fs::exists(root.parent_path() / "escape"), "do not write outside sandbox");

    fs::remove_all(root, ec);
    std::cout << "archive builtin tests passed\n";
    return 0;
}
