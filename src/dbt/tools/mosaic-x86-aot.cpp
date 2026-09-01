/*
 * Mosaic — experimental x86-64 AOT compiler CLI.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <iostream>
#include <string>

#include <mosaic/dbt/X86AOTCompiler.h>

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: mosaic-x86-aot <Intel Mach-O> <output.aotx>\n";
        return 2;
    }

    mosaic::dbt::X86AOTCompileReport report;
    const auto status = mosaic::dbt::X86AOTCompiler().compileMachO(argv[1], argv[2], report);
    if (!status) {
        std::cerr << "translation failed: " << status.message << '\n';
        return 1;
    }

    std::cout << "translated " << report.translatedBlocks << " blocks / "
              << report.translatedGuestBytes << " guest bytes -> "
              << report.emittedHostBytes << " AArch64 bytes";
    if (report.unresolvedDirectTargets != 0) {
        std::cout << " (" << report.unresolvedDirectTargets
                  << " runtime-resolved direct targets)";
    }
    std::cout << '\n';
    return 0;
}
