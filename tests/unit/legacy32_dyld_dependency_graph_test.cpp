/*
 * Mosaic — ARM32 dyld dependency-graph contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/Dyld32DependencyGraph.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <unistd.h>

using namespace mosaic::legacy32;

namespace {

constexpr uint32_t kCpuTypeArm = 12U;
constexpr uint32_t kCpuSubtypeArmV7 = 9U;
constexpr uint32_t kMachExecute = 2U;
constexpr uint32_t kMachDylib = 6U;
constexpr uint32_t kLoadDylib = 0x0cU;
constexpr uint32_t kIdDylib = 0x0dU;
constexpr uint32_t kLoadWeakDylib = 0x80000018U;
constexpr uint32_t kRPath = 0x8000001cU;

void appendLE32(std::vector<uint8_t>& bytes, uint32_t value) {
    bytes.push_back(static_cast<uint8_t>(value));
    bytes.push_back(static_cast<uint8_t>(value >> 8U));
    bytes.push_back(static_cast<uint8_t>(value >> 16U));
    bytes.push_back(static_cast<uint8_t>(value >> 24U));
}

void putLE32(std::vector<uint8_t>& bytes, size_t offset, uint32_t value) {
    bytes[offset + 0U] = static_cast<uint8_t>(value);
    bytes[offset + 1U] = static_cast<uint8_t>(value >> 8U);
    bytes[offset + 2U] = static_cast<uint8_t>(value >> 16U);
    bytes[offset + 3U] = static_cast<uint8_t>(value >> 24U);
}

size_t align4(size_t value) {
    return (value + 3U) & ~size_t{3U};
}

std::vector<uint8_t> stringCommand(uint32_t command,
                                   uint32_t fixedSize,
                                   std::string_view value) {
    const size_t commandSize = align4(static_cast<size_t>(fixedSize) + value.size() + 1U);
    assert(commandSize <= std::numeric_limits<uint32_t>::max());
    std::vector<uint8_t> bytes(commandSize, 0U);
    putLE32(bytes, 0U, command);
    putLE32(bytes, 4U, static_cast<uint32_t>(commandSize));
    putLE32(bytes, 8U, fixedSize);
    for (size_t index = 0; index < value.size(); ++index) {
        bytes[fixedSize + index] = static_cast<uint8_t>(value[index]);
    }
    return bytes;
}

std::vector<uint8_t> makeImage(
    uint32_t fileType,
    std::string_view installName,
    const std::vector<std::string>& runPaths,
    const std::vector<std::pair<uint32_t, std::string>>& dependencies) {
    std::vector<std::vector<uint8_t>> commands;
    if (fileType == kMachDylib) {
        commands.push_back(stringCommand(kIdDylib, 24U, installName));
    }
    for (const std::string& runPath : runPaths) {
        commands.push_back(stringCommand(kRPath, 12U, runPath));
    }
    for (const auto& dependency : dependencies) {
        commands.push_back(stringCommand(dependency.first, 24U, dependency.second));
    }

    size_t commandBytes = 0U;
    for (const auto& command : commands) commandBytes += command.size();
    assert(commands.size() <= std::numeric_limits<uint32_t>::max());
    assert(commandBytes <= std::numeric_limits<uint32_t>::max());

    std::vector<uint8_t> bytes(28U, 0U);
    putLE32(bytes, 0U, 0xfeedfaceU);
    putLE32(bytes, 4U, kCpuTypeArm);
    putLE32(bytes, 8U, kCpuSubtypeArmV7);
    putLE32(bytes, 12U, fileType);
    putLE32(bytes, 16U, static_cast<uint32_t>(commands.size()));
    putLE32(bytes, 20U, static_cast<uint32_t>(commandBytes));
    putLE32(bytes, 24U, 0U);
    for (const auto& command : commands) {
        bytes.insert(bytes.end(), command.begin(), command.end());
    }
    return bytes;
}

void writeFile(const std::filesystem::path& path,
               const std::vector<uint8_t>& bytes) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    assert(stream.good());
}

}  // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-dyld32-graph-" +
         std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);

    const auto mainFile = root / "Legacy";
    const auto aFile = root / "A";
    const auto bFile = root / "B";

    writeFile(mainFile, makeImage(
        kMachExecute, {},
        {"@executable_path/Frameworks"},
        {
            {kLoadDylib, "@rpath/A.framework/A"},
            {kLoadWeakDylib, "@rpath/Missing.framework/Missing"},
        }));

    writeFile(aFile, makeImage(
        kMachDylib, "@rpath/A.framework/A",
        {"@loader_path/.."},
        {{kLoadDylib, "@rpath/B.framework/B"}}));

    writeFile(bFile, makeImage(
        kMachDylib, "@rpath/B.framework/B",
        {},
        {{kLoadDylib, "@rpath/A.framework/A"}}));

    const std::unordered_map<std::string, std::string> files = {
        {"/Applications/Legacy.app/Frameworks/A.framework/A", aFile.string()},
        {"/Applications/Legacy.app/Frameworks/B.framework/B", bFile.string()},
    };

    const Dyld32ImageLocator locator = [&](std::string_view guestPath,
                                            std::string& sourcePath) {
        const auto found = files.find(std::string(guestPath));
        if (found == files.end()) {
            return mosaic::core::Status::error(
                mosaic::core::StatusCode::NotFound, "guest image not staged");
        }
        sourcePath = found->second;
        return mosaic::core::Status::ok();
    };

    Dyld32DependencyGraph graph;
    Dyld32DependencyGraphConfig config;
    config.maximumImages = 8U;
    config.maximumDependenciesPerImage = 8U;
    config.maximumLoadDepth = 8U;

    // Exercise canonical root identity as part of cycle detection.
    assert(Dyld32DependencyGraphBuilder::build(
        mainFile.string(), "/Applications/Legacy.app/./Legacy",
        locator, config, graph));

    assert(graph.mainNode == 0U);
    assert(graph.nodes.size() == 3U);
    assert(graph.nodes[0].guestPath == "/Applications/Legacy.app/Legacy");
    assert(graph.nodes[1].guestPath ==
           "/Applications/Legacy.app/Frameworks/A.framework/A");
    assert(graph.nodes[2].guestPath ==
           "/Applications/Legacy.app/Frameworks/B.framework/B");

    assert(graph.nodes[0].runPathStack.size() == 1U);
    assert(graph.nodes[0].runPathStack[0] ==
           "/Applications/Legacy.app/Frameworks");
    assert(graph.nodes[1].runPathStack == graph.nodes[0].runPathStack);
    assert(graph.nodes[2].runPathStack == graph.nodes[0].runPathStack);

    assert(graph.nodes[0].dependencies.size() == 2U);
    const auto& aEdge = graph.nodes[0].dependencies[0];
    assert(aEdge.ordinalIndex == 0U);
    assert(!aEdge.weak && !aEdge.reexport && !aEdge.missingWeak);
    assert(aEdge.targetNode == 1U);

    const auto& weakMissing = graph.nodes[0].dependencies[1];
    assert(weakMissing.ordinalIndex == 1U);
    assert(weakMissing.weak && weakMissing.missingWeak);
    assert(weakMissing.targetNode == std::numeric_limits<size_t>::max());

    assert(graph.nodes[1].dependencies.size() == 1U);
    assert(graph.nodes[1].dependencies[0].targetNode == 2U);

    // B -> A closes the cycle and must reuse node 1, not create a fourth node.
    assert(graph.nodes[2].dependencies.size() == 1U);
    assert(graph.nodes[2].dependencies[0].targetNode == 1U);
    assert(graph.nodes[1].loadDepth == 1U);
    assert(graph.nodes[2].loadDepth == 2U);

    // Tight image caps fail closed before graph growth can exceed policy.
    auto bounded = config;
    bounded.maximumImages = 2U;
    Dyld32DependencyGraph rejected;
    assert(!Dyld32DependencyGraphBuilder::build(
        mainFile.string(), "/Applications/Legacy.app/Legacy",
        locator, bounded, rejected));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
