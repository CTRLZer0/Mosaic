/*
 * Mosaic — Mach-O static code discovery contract tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <vector>

#include <mosaic/loader/MachOCodeDiscovery.h>
#include <mosaic/loader/MachODylibBuilder.h>
#include <mosaic/loader/MachOLoader.h>
#include <mosaic/loader/MappedImage.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void writeLittle64(std::array<uint8_t, 8>& bytes, uint64_t value) {
    for (size_t index = 0; index < bytes.size(); ++index) {
        bytes[index] = static_cast<uint8_t>(value >> (index * 8U));
    }
}

const mosaic::loader::MachOBuiltSection* findSection(
    const mosaic::loader::MachODylibBuildResult& image,
    const char* segmentName,
    const char* sectionName) {
    for (const auto& section : image.sections) {
        if (section.segmentName == segmentName && section.sectionName == sectionName) {
            return &section;
        }
    }
    return nullptr;
}

}  // namespace

int main() {
    using namespace mosaic::loader;

    // Build once to obtain the stable preferred __text address, then rebuild
    // with that address stored in an S_MOD_INIT_FUNC_POINTERS section. This
    // exercises the same builder -> loader -> discovery path used by generated
    // Mosaic images without relying on a fixture binary.
    const std::array<uint8_t, 4> code{0xc0, 0x03, 0x5f, 0xd6};  // RET X30
    std::array<uint8_t, 8> initializer{};

    MachODylibBuildOptions options;
    options.installName = "@rpath/MosaicCodeDiscoveryFixture.dylib";

    const auto makeSegments = [&](std::span<const uint8_t> initializerBytes) {
        std::vector<MachODylibSegmentInput> segments;
        segments.push_back({"__TEXT", "__text", code, 5, 5, 0, 2});
        segments.push_back({"__DATA_CONST", "__mod_init_func", initializerBytes,
                            3, 1, 0x9U, 3});
        return segments;
    };

    MachODylibBuildResult first;
    auto segments = makeSegments(initializer);
    auto status = MachODylibBuilder().build(options, segments, first);
    require(static_cast<bool>(status), "fixture Mach-O first pass builds");
    const auto* firstText = findSection(first, "__TEXT", "__text");
    require(firstText != nullptr && firstText->virtualAddress != 0,
            "fixture exposes a preferred __text address");

    writeLittle64(initializer, firstText->virtualAddress);
    segments = makeSegments(initializer);
    MachODylibBuildResult built;
    status = MachODylibBuilder().build(options, segments, built);
    require(static_cast<bool>(status), "fixture Mach-O final pass builds");
    const auto* text = findSection(built, "__TEXT", "__text");
    require(text != nullptr && text->virtualAddress == firstText->virtualAddress,
            "builder layout remains stable while initializer payload changes");

    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
        ("mosaic-code-discovery-" + std::to_string(nonce) + ".dylib");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } cleanup{path};

    {
        std::ofstream stream(path, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char*>(built.bytes.data()),
                     static_cast<std::streamsize>(built.bytes.size()));
        require(static_cast<bool>(stream), "fixture writes to disk");
    }

    MappedImage image;
    status = MachOLoader().materializeImage(path.string(), 0, image);
    require(static_cast<bool>(status), "existing loader materializes discovery fixture");

    std::vector<MachOCodeSeed> seeds;
    MachOCodeDiscoveryReport report;
    status = MachOCodeDiscovery().discover(image, seeds, &report);
    require(static_cast<bool>(status), "Mach-O code discovery succeeds");

    const uint32_t initializerSource =
        static_cast<uint32_t>(MachOCodeSeedSource::InitializerPointer);
    bool foundInitializer = false;
    for (const auto& seed : seeds) {
        if (seed.address == text->virtualAddress &&
            (seed.sources & initializerSource) != 0U) {
            foundInitializer = true;
            break;
        }
    }
    require(foundInitializer,
            "S_MOD_INIT_FUNC_POINTERS contributes a pre-execution code seed");
    require(report.initializerPointerSeeds == 1,
            "initializer seed is represented in discovery diagnostics");

    std::cout << "Mach-O code discovery contracts passed\n";
    return 0;
}
