/*
 * Mosaic — Mach-O dependency-graph symbol resolver contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <cstdlib>
#include <iostream>
#include <vector>

#include <mosaic/loader/MachOGraphSymbolResolver.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

mosaic::loader::ExportedSymbol exportSymbol(const char* name, uint64_t offset) {
    mosaic::loader::ExportedSymbol symbol;
    symbol.name = name;
    symbol.imageOffset = offset;
    return symbol;
}

}  // namespace

int main() {
    using namespace mosaic::loader;

    MachODependencyGraphResult graph;
    graph.nodes.resize(3);
    graph.nodes[0].path = "/Guest.app/Contents/MacOS/App";
    graph.nodes[1].path = "/Guest.app/Contents/Frameworks/A.dylib";
    graph.nodes[2].path = "/Guest.app/Contents/Frameworks/B.dylib";

    graph.nodes[1].image.exports.push_back(exportSymbol("_direct", 0x120));
    graph.nodes[2].image.exports.push_back(exportSymbol("_impl", 0x340));

    ExportedSymbol reexport;
    reexport.name = "_public";
    reexport.importName = "_impl";
    reexport.flags = 0x08U;
    reexport.reexportOrdinal = 1;
    graph.nodes[1].image.exports.push_back(reexport);

    graph.edges.push_back({0, size_t{1}, 0, MachODependencyEdgeKind::Regular,
                           MachODependencyTargetKind::PrivateImage,
                           "@rpath/A.dylib", graph.nodes[1].path});
    graph.edges.push_back({1, size_t{2}, 0, MachODependencyEdgeKind::Reexport,
                           MachODependencyTargetKind::PrivateImage,
                           "@rpath/B.dylib", graph.nodes[2].path});
    graph.edges.push_back({0, std::nullopt, 1, MachODependencyEdgeKind::Regular,
                           MachODependencyTargetKind::ExternalSystem,
                           "/usr/lib/libSystem.B.dylib", {}});

    const std::vector<uint64_t> bases{0x100000000ULL, 0x200000000ULL,
                                      0x300000000ULL};
    MachOGraphSymbolResolver resolver;
    MachOSymbolResolution resolved;

    ImportedSymbol direct;
    direct.name = "_direct";
    direct.libraryOrdinal = 1;
    auto status = resolver.resolve(graph, bases, 0, direct, resolved);
    require(static_cast<bool>(status), "direct dependency symbol resolves");
    require(resolved.kind == MachOSymbolTargetKind::PrivateImage &&
                resolved.imageIndex == size_t{1} &&
                resolved.targetAddress == bases[1] + 0x120,
            "direct export resolves to planned guest address");

    ImportedSymbol throughReexport;
    throughReexport.name = "_public";
    throughReexport.libraryOrdinal = 1;
    status = resolver.resolve(graph, bases, 0, throughReexport, resolved);
    require(static_cast<bool>(status), "reexported symbol resolves");
    require(resolved.kind == MachOSymbolTargetKind::PrivateImage &&
                resolved.imageIndex == size_t{2} &&
                resolved.targetAddress == bases[2] + 0x340,
            "reexport follows dependency ordinal and renamed import");

    ImportedSymbol system;
    system.name = "_malloc";
    system.libraryOrdinal = 2;
    status = resolver.resolve(graph, bases, 0, system, resolved);
    require(static_cast<bool>(status), "system import classification succeeds");
    require(resolved.kind == MachOSymbolTargetKind::ExternalSystem &&
                resolved.installName == "/usr/lib/libSystem.B.dylib",
            "system dependency remains an external-system target");

    ImportedSymbol mainSymbol;
    graph.nodes[0].image.exports.push_back(exportSymbol("_main_api", 0x80));
    mainSymbol.name = "_main_api";
    mainSymbol.libraryOrdinal = -1;
    status = resolver.resolve(graph, bases, 2, mainSymbol, resolved);
    require(static_cast<bool>(status), "main executable ordinal resolves");
    require(resolved.kind == MachOSymbolTargetKind::PrivateImage &&
                resolved.imageIndex == size_t{0} &&
                resolved.targetAddress == bases[0] + 0x80,
            "main executable ordinal targets root node");

    std::cout << "Mach-O graph symbol resolver contracts passed\n";
    return 0;
}
