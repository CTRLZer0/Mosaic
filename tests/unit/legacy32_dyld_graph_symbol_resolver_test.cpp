/*
 * Mosaic — ARM32 dyld graph symbol-resolution contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <Dyld32GraphSymbolResolver.h>

#include <cassert>
#include <cstdint>
#include <limits>
#include <vector>

using namespace mosaic::legacy32;

namespace {

mosaic::loader::SegmentInfo text(uint32_t address) {
    mosaic::loader::SegmentInfo segment;
    segment.name = "__TEXT";
    segment.virtualAddress = address;
    segment.virtualSize = 0x1000U;
    segment.initialProtection = 0x05;
    return segment;
}

mosaic::loader::ExportedSymbol regular(const char* name,
                                       uint32_t imageOffset,
                                       uint64_t flags = 0U) {
    mosaic::loader::ExportedSymbol symbol;
    symbol.name = name;
    symbol.imageOffset = imageOffset;
    symbol.flags = flags;
    return symbol;
}

mosaic::loader::ExportedSymbol reexported(const char* name,
                                          const char* importName,
                                          uint64_t ordinal) {
    mosaic::loader::ExportedSymbol symbol;
    symbol.name = name;
    symbol.importName = importName;
    symbol.flags = 0x08U;
    symbol.reexportOrdinal = ordinal;
    return symbol;
}

Dyld32BindRequest request(const char* symbol, int32_t ordinal, bool weak = false) {
    Dyld32BindRequest bind;
    bind.symbolName = symbol;
    bind.libraryOrdinal = ordinal;
    bind.weakImport = weak;
    return bind;
}

}  // namespace

int main() {
    constexpr uint64_t weakDefinition = 0x04U;
    constexpr uint64_t absolute = 0x02U;

    Dyld32DependencyGraph graph;
    graph.mainNode = 0U;
    graph.nodes.resize(3U);

    auto& main = graph.nodes[0];
    main.guestPath = "/Applications/Legacy.app/Legacy";
    main.image.type = mosaic::loader::ImageType::Executable;
    main.image.architecture = mosaic::loader::Architecture::Armv7;
    main.image.segments.push_back(text(0x1000U));
    main.image.exports.push_back(regular("_main", 0x100U));
    main.image.exports.push_back(regular("_coalesced", 0x120U, weakDefinition));
    main.image.exports.push_back(regular("_absolute", 0x1234U, absolute));

    Dyld32DependencyEdge mainToA;
    mainToA.ordinalIndex = 0U;
    mainToA.installName = "@rpath/A.framework/A";
    mainToA.targetNode = 1U;
    main.dependencies.push_back(mainToA);

    Dyld32DependencyEdge mainToLibstdcxx;
    mainToLibstdcxx.ordinalIndex = 1U;
    mainToLibstdcxx.installName = "/usr/lib/libstdc++.6.dylib";
    mainToLibstdcxx.resolvedGuestPath = mainToLibstdcxx.installName;
    mainToLibstdcxx.platform = true;
    main.dependencies.push_back(mainToLibstdcxx);

    auto& a = graph.nodes[1];
    a.guestPath = "/Applications/Legacy.app/Frameworks/A.framework/A";
    a.image.type = mosaic::loader::ImageType::DynamicLibrary;
    a.image.architecture = mosaic::loader::Architecture::Armv7;
    a.image.segments.push_back(text(0x4000U));
    a.image.exports.push_back(regular("_foo", 0x80U));
    a.image.exports.push_back(reexported("_alias", "_bar", 1U));
    a.image.exports.push_back(reexported("_roundtrip", "_back", 1U));

    Dyld32DependencyEdge aToB;
    aToB.ordinalIndex = 0U;
    aToB.installName = "@rpath/B.framework/B";
    aToB.targetNode = 2U;
    aToB.reexport = true;
    a.dependencies.push_back(aToB);

    auto& b = graph.nodes[2];
    b.guestPath = "/Applications/Legacy.app/Frameworks/B.framework/B";
    b.image.type = mosaic::loader::ImageType::DynamicLibrary;
    b.image.architecture = mosaic::loader::Architecture::Armv7;
    b.image.segments.push_back(text(0x8000U));
    b.image.exports.push_back(regular("_bar", 0x40U));
    b.image.exports.push_back(regular("_coalesced", 0x60U));
    b.image.exports.push_back(reexported("_back", "_foo", 1U));

    Dyld32DependencyEdge bToA;
    bToA.ordinalIndex = 0U;
    bToA.installName = "@rpath/A.framework/A";
    bToA.targetNode = 1U;
    b.dependencies.push_back(bToA);

    const std::vector<Dyld32ImageRuntimeLayout> layouts = {
        {.slide = 0x10000},
        {.slide = 0x20000},
        {.slide = 0x30000},
    };

    uint32_t address = 0U;

    // Positive ordinals index the source image's original LC_LOAD_* order.
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("_foo", 1), address));
    assert(address == 0x24080U);

    // SELF and MAIN_EXECUTABLE are resolved entirely inside the guest graph.
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 1U, request("_foo", 0), address));
    assert(address == 0x24080U);
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 1U, request("_main", -1), address));
    assert(address == 0x11100U);

    // Re-export ordinal 1 on A forwards _alias to B::_bar.
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 1U, request("_alias", 0), address));
    assert(address == 0x38040U);

    // A valid renamed chain may re-enter the same image under another symbol:
    // A::_roundtrip -> B::_back -> A::_foo. The cycle key is (image,symbol).
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 1U, request("_roundtrip", 0), address));
    assert(address == 0x24080U);

    // Flat lookup follows deterministic dyld map-dependents order.
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("_bar", -2), address));
    assert(address == 0x38040U);

    // Weak coalescing prefers B's strong definition over the earlier weak main definition.
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("_coalesced", -3), address));
    assert(address == 0x38060U);

    // Old ARMv7 libstdc++ RTTI is commonly emitted through weak-bind with no
    // dylib ordinal. A unique C++ runtime platform dependency is authoritative.
    bool sawCxxPlatform = false;
    const Dyld32ExternalSymbolResolver platformResolver =
        [&](std::string_view installName, const Dyld32BindRequest& bind, uint32_t& out) {
            sawCxxPlatform = installName == "/usr/lib/libstdc++.6.dylib" &&
                             bind.symbolName == "__ZTISt9exception";
            out = 0xf0000040U;
            return mosaic::core::Status::ok();
        };
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("__ZTISt9exception", -3), address, platformResolver));
    assert(sawCxxPlatform && address == 0xf0000040U);

    // Global operator new/delete manglings are also part of the C++ runtime
    // namespace and old ARMv7 binaries frequently weak-bind them.
    bool sawCxxDelete = false;
    const Dyld32ExternalSymbolResolver deleteResolver =
        [&](std::string_view installName, const Dyld32BindRequest& bind, uint32_t& out) {
            sawCxxDelete = installName == "/usr/lib/libstdc++.6.dylib" &&
                           bind.symbolName == "__ZdaPv";
            out = 0xf0000044U;
            return mosaic::core::Status::ok();
        };
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("__ZdaPv", -3), address, deleteResolver));
    assert(sawCxxDelete && address == 0xf0000044U);

    // Application-defined C++ manglings must not be stolen by libstdc++.
    assert(!Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("__Z10fatalerrorPKcz", -3), address, platformResolver));

    // Absolute exports are not slid.
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("_absolute", 0), address));
    assert(address == 0x1234U);

    // An unresolved weak import becomes the ABI-required null pointer.
    assert(Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("_missing", 1, true), address));
    assert(address == 0U);
    assert(!Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("_missing", 1, false), address));

    // Graph corruption must not silently reinterpret a positive ordinal.
    graph.nodes[0].dependencies[0].ordinalIndex = 7U;
    assert(!Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 0U, request("_foo", 1), address));
    graph.nodes[0].dependencies[0].ordinalIndex = 0U;

    // The same invariant applies while traversing re-export ordinals.
    graph.nodes[1].dependencies[0].ordinalIndex = 3U;
    assert(!Dyld32GraphSymbolResolver::resolve(
        graph, layouts, 1U, request("_alias", 0), address));

    return 0;
}
