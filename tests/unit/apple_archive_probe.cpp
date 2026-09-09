/*
 * Mosaic — Apple archive backend probe.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/packaging/archive/AppleArchiveUnpacker.h>

#include <filesystem>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: mosaic_apple_archive_probe <input.xip> <destination>\n";
        return 2;
    }

    namespace archive = mosaic::packaging::archive;
    archive::ExtractOptions options;
    std::uint64_t lastPercent = 101;
    options.progress = [&lastPercent](std::uint64_t processed, std::uint64_t total) {
        if (total == 0) return;
        const auto percent = processed * 100 / total;
        if (percent == lastPercent) return;
        lastPercent = percent;
        std::cerr << "xip-progress=" << percent << "%\n";
    };
    archive::ExtractReport report;
    const auto status = archive::AppleArchiveUnpacker::unpackXip(
        std::filesystem::path(argv[1]), std::filesystem::path(argv[2]), options, &report);
    if (!status) {
        std::cerr << "xip-error=" << static_cast<int>(status.code)
                  << ":" << status.message << "\n";
        return 1;
    }

    std::cout << "files=" << report.files << "\n"
              << "directories=" << report.directories << "\n"
              << "symlinks=" << report.symlinks << "\n"
              << "hardlinks=" << report.hardlinks << "\n"
              << "bytes=" << report.bytesWritten << "\n";
    for (const auto& bundle : report.applicationBundles)
        std::cout << "app=" << bundle.string() << "\n";
    return 0;
}
