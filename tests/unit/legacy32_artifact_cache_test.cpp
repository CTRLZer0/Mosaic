/*
 * Mosaic — AOT32 artifact cache contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/legacy32/AOT32ArtifactCache.h>
#include <mosaic/legacy32/AOT32ExecutionABI.h>

#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

using namespace mosaic::legacy32;

namespace {

AOT32Artifact makeArtifact() {
    AOT32Artifact artifact;
    artifact.header.flags = kAOT32FlagEntryThumb;
    artifact.header.guestEntryPoint = 0x1000U;
    artifact.header.blockCount = 1U;
    artifact.header.blockTableOffset = sizeof(AOT32Header);
    artifact.header.thunkTableOffset =
        artifact.header.blockTableOffset + sizeof(AOT32BlockRecord);
    artifact.header.codeOffset = kAOT32CodeAlignment;
    artifact.header.codeSize = 4U;

    AOT32BlockRecord block;
    block.guestPC = 0x1000U;
    block.guestSize = 2U;
    block.hostCodeOffset = 0U;
    block.hostCodeSize = 4U;
    block.mode = AOT32BlockMode::Thumb;
    artifact.blocks.push_back(block);
    artifact.code = {0x00U, 0x00U, 0x00U, 0x00U};
    return artifact;
}

AOT32CacheIdentity identity() {
    AOT32CacheIdentity value;
    value.sourceSHA256 =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789ABCDEF";
    value.sliceOffset = 0x1000U;
    value.sliceSize = 0x2000U;
    value.compilerVersion = 7U;
    value.executionABIVersion = AOT32ExecutionABI::kVersion;
    value.compatibilityProfile = "ios-10.3.4-armv7";
    return value;
}

}  // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-aot32-cache-" +
         std::to_string(static_cast<long long>(::getpid())));
    std::filesystem::create_directories(root);
    const auto path = root / "guest.mo32";

    const auto artifact = makeArtifact();
    auto id = identity();
    std::string keyA;
    std::string keyB;
    assert(AOT32ArtifactCache::key(id, keyA));
    id.sourceSHA256 =
        "0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF";
    assert(AOT32ArtifactCache::key(id, keyB));
    assert(keyA == keyB); // hash case is normalized

    AOT32ArtifactManifest manifest;
    manifest.identity = id;
    manifest.blockCount = artifact.blocks.size();
    manifest.codeSize = artifact.code.size();
    manifest.seedCount = 11U;
    manifest.unsupportedInstructionCount = 0U;
    assert(AOT32ArtifactCache::storeAtomic(path.string(), artifact, manifest));
    assert(std::filesystem::exists(path));
    assert(std::filesystem::exists(AOT32ArtifactCache::manifestPath(path.string())));

    AOT32Artifact loaded;
    AOT32ArtifactManifest loadedManifest;
    assert(AOT32ArtifactCache::loadValidated(path.string(), id, loaded,
                                             &loadedManifest));
    assert(loaded.blocks.size() == 1U);
    assert(loaded.code == artifact.code);
    assert(loadedManifest.seedCount == 11U);

    // Any compiler/runtime/profile/slice change invalidates the entry.
    auto stale = id;
    ++stale.compilerVersion;
    assert(!AOT32ArtifactCache::loadValidated(path.string(), stale, loaded, nullptr));
    stale = id;
    ++stale.executionABIVersion;
    assert(!AOT32ArtifactCache::loadValidated(path.string(), stale, loaded, nullptr));
    stale = id;
    stale.compatibilityProfile = "ios-10.3.3-armv7";
    assert(!AOT32ArtifactCache::loadValidated(path.string(), stale, loaded, nullptr));
    stale = id;
    ++stale.sliceOffset;
    assert(!AOT32ArtifactCache::loadValidated(path.string(), stale, loaded, nullptr));

    // Manifest corruption also degrades to a cache miss, never trusted bytes.
    {
        std::ofstream stream(AOT32ArtifactCache::manifestPath(path.string()),
                             std::ios::binary | std::ios::trunc);
        stream << "format=999\n";
    }
    assert(!AOT32ArtifactCache::loadValidated(path.string(), id, loaded, nullptr));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return 0;
}
