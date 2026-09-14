/*
 * Mosaic — ARM32 Mach-O dependency graph contract tests.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <mosaic/loader/MachODependencyGraph.h>
#include <mosaic/loader/MachOImageInspector.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

void writeLittle32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3U] = static_cast<uint8_t>(value >> 24U);
}

void writeBig32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset] = static_cast<uint8_t>(value >> 24U);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 3U] = static_cast<uint8_t>(value);
}

std::vector<uint8_t> thinArm32(uint32_t fileType) {
    std::vector<uint8_t> bytes(28U, 0U);
    writeLittle32(bytes, 0U, 0xfeedfaceU);
    writeLittle32(bytes, 4U, 12U);
    writeLittle32(bytes, 8U, 9U);
    writeLittle32(bytes, 12U, fileType);
    return bytes;
}

std::vector<uint8_t> thinArm64(uint32_t fileType) {
    std::vector<uint8_t> bytes(32U, 0U);
    writeLittle32(bytes, 0U, 0xfeedfacfU);
    writeLittle32(bytes, 4U, 0x0100000cU);
    writeLittle32(bytes, 12U, fileType);
    return bytes;
}

std::vector<uint8_t> fatArm32AndArm64Dylib() {
    const auto modern = thinArm64(6U);
    const auto legacy = thinArm32(6U);
    constexpr size_t tableSize = 8U + 2U * 20U;
    const size_t modernOffset = tableSize;
    const size_t legacyOffset = modernOffset + modern.size();

    std::vector<uint8_t> bytes(legacyOffset + legacy.size(), 0U);
    writeBig32(bytes, 0U, 0xcafebabeU);
    writeBig32(bytes, 4U, 2U);

    writeBig32(bytes, 8U, 0x0100000cU);
    writeBig32(bytes, 12U, 0U);
    writeBig32(bytes, 16U, static_cast<uint32_t>(modernOffset));
    writeBig32(bytes, 20U, static_cast<uint32_t>(modern.size()));

    writeBig32(bytes, 28U, 12U);
    writeBig32(bytes, 32U, 9U);
    writeBig32(bytes, 36U, static_cast<uint32_t>(legacyOffset));
    writeBig32(bytes, 40U, static_cast<uint32_t>(legacy.size()));

    std::copy(modern.begin(), modern.end(), bytes.begin() + modernOffset);
    std::copy(legacy.begin(), legacy.end(), bytes.begin() + legacyOffset);
    return bytes;
}

std::vector<uint8_t> arm64ExecutableWithDependency(const std::string& dependency) {
    const size_t commandSize = (24U + dependency.size() + 1U + 7U) & ~size_t{7U};
    std::vector<uint8_t> bytes(32U + commandSize, 0U);
    writeLittle32(bytes, 0U, 0xfeedfacfU);
    writeLittle32(bytes, 4U, 0x0100000cU);
    writeLittle32(bytes, 12U, 2U);
    writeLittle32(bytes, 16U, 1U);
    writeLittle32(bytes, 20U, static_cast<uint32_t>(commandSize));

    constexpr size_t commandOffset = 32U;
    writeLittle32(bytes, commandOffset, 0x0cU);
    writeLittle32(bytes, commandOffset + 4U, static_cast<uint32_t>(commandSize));
    writeLittle32(bytes, commandOffset + 8U, 24U);
    std::copy(dependency.begin(), dependency.end(), bytes.begin() + commandOffset + 24U);
    return bytes;
}

std::vector<uint8_t> arm32ExecutableWithDependency(const std::string& dependency) {
    const size_t commandSize = (24U + dependency.size() + 1U + 3U) & ~size_t{3U};
    std::vector<uint8_t> bytes(28U + commandSize, 0U);
    writeLittle32(bytes, 0U, 0xfeedfaceU);
    writeLittle32(bytes, 4U, 12U);
    writeLittle32(bytes, 8U, 9U);
    writeLittle32(bytes, 12U, 2U);
    writeLittle32(bytes, 16U, 1U);
    writeLittle32(bytes, 20U, static_cast<uint32_t>(commandSize));

    constexpr size_t commandOffset = 28U;
    writeLittle32(bytes, commandOffset, 0x0cU);
    writeLittle32(bytes, commandOffset + 4U, static_cast<uint32_t>(commandSize));
    writeLittle32(bytes, commandOffset + 8U, 24U);
    std::copy(dependency.begin(), dependency.end(), bytes.begin() + commandOffset + 24U);
    return bytes;
}

std::filesystem::path writeFixture(const std::vector<uint8_t>& bytes, const char* label) {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
                      ("mosaic-arm32-graph-" + std::to_string(nonce) + label);
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(stream), "ARM32 graph fixture writes to disk");
    return path;
}

struct Cleanup {
    std::vector<std::filesystem::path> paths;
    ~Cleanup() {
        std::error_code ignored;
        for (const auto& path : paths)
            std::filesystem::remove(path, ignored);
    }
};

} // namespace

int main() {
    using namespace mosaic::loader;

    Cleanup cleanup;
    const auto fatDependency = writeFixture(fatArm32AndArm64Dylib(), "-fat.dylib");
    cleanup.paths.push_back(fatDependency);
    const auto root = writeFixture(arm32ExecutableWithDependency(fatDependency.string()), "-root");
    cleanup.paths.push_back(root);

    ImageInfo defaultInspection;
    auto status = MachOImageInspector().inspectImage(fatDependency.string(), defaultInspection);
    require(static_cast<bool>(status) && defaultInspection.architecture == Architecture::Arm64,
            "default FAT inspection continues to prefer the modern slice");

    MachODependencyResolver resolver({
        .executablePath = root.string(),
        .searchRoots = {},
        .allowAbsoluteSystemPaths = true,
    });
    MachODependencyGraphResult graph;
    status = MachODependencyGraph().build(root.string(), resolver, graph);
    require(static_cast<bool>(status), "dependency graph accepts ARMv7 root and FAT dependency");
    require(graph.nodes.size() == 2U && graph.edges.size() == 1U,
            "ARMv7 graph expands its private dependency exactly once");
    require(graph.nodes[0].image.architecture == Architecture::Armv7 &&
                graph.nodes[1].image.architecture == Architecture::Armv7,
            "ARMv7 graph preserves the ARM32 architecture family across FAT dependencies");

    const auto modernOnly = writeFixture(thinArm64(6U), "-arm64-only.dylib");
    cleanup.paths.push_back(modernOnly);
    const auto incompatibleRoot =
        writeFixture(arm32ExecutableWithDependency(modernOnly.string()), "-incompatible-root");
    cleanup.paths.push_back(incompatibleRoot);

    MachODependencyResolver incompatibleResolver({
        .executablePath = incompatibleRoot.string(),
        .searchRoots = {},
        .allowAbsoluteSystemPaths = true,
    });
    MachODependencyGraphResult incompatibleGraph;
    status = MachODependencyGraph().build(incompatibleRoot.string(), incompatibleResolver,
                                          incompatibleGraph);
    require(!status && status.code == mosaic::core::StatusCode::Unsupported,
            "ARMv7 graph rejects a dependency with no ARM32 slice");

    const auto legacyOnly = writeFixture(thinArm32(6U), "-arm32-only.dylib");
    cleanup.paths.push_back(legacyOnly);
    const auto modernRoot =
        writeFixture(arm64ExecutableWithDependency(legacyOnly.string()), "-arm64-root");
    cleanup.paths.push_back(modernRoot);

    MachODependencyResolver modernResolver({
        .executablePath = modernRoot.string(),
        .searchRoots = {},
        .allowAbsoluteSystemPaths = true,
    });
    MachODependencyGraphResult modernGraph;
    status = MachODependencyGraph().build(modernRoot.string(), modernResolver, modernGraph);
    require(!status && status.code == mosaic::core::StatusCode::Unsupported,
            "modern graph rejects a dependency with only an ARM32 slice");

    std::cout << "ARM32 Mach-O dependency graph contracts passed\n";
    return 0;
}
