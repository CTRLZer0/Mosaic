/*
 * Mosaic — runtime/toolchain package update tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Manifest persistence, package policy, version selection and rollback contracts.
 * Changelog:
 * - 2026-08-29: cover data-only compatibility-pack payloads and provider defaults.
 * - 2026-08-29: cover display name/summary persistence.
 * - 2026-08-29: cover audience metadata and backwards-compatible all-audience default.
 * - 2026-08-29: cover category/dependency/bootstrap/auto-update metadata.
 * - 2026-08-29: cover canonical manifest persistence and package discovery.
 */
#include <mosaic/runtime/RuntimePackage.h>
#include <mosaic/runtime/RuntimePackageStore.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using mosaic::runtime::RuntimePackageAudience;
using mosaic::runtime::RuntimePackageCategory;
using mosaic::runtime::RuntimePackageManifest;
using mosaic::runtime::RuntimePackagePayload;
using mosaic::runtime::RuntimePackageStore;
using mosaic::runtime::compareRuntimeVersions;
using mosaic::runtime::parseRuntimePackageManifest;
using mosaic::runtime::selectRuntimeArtifact;
using mosaic::runtime::serializeRuntimePackageManifest;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "runtime-package test failed: " << message << '\n';
        std::abort();
    }
}

std::string manifest(std::string_view version, bool includeAudience = true,
                     bool includeDisplayMetadata = true) {
    return std::string(
        "schema=1\n"
        "id=org.mosaic.runtime.node\n") +
        (includeDisplayMetadata
             ? "name=Node.js\nsummary=JavaScript runtime with npm and npx.\n"
             : "") +
        "kind=node\n"
        "category=runtime\n" +
        (includeAudience ? "audience=developer\n" : "") +
        "channel=lts\n"
        "version=" + std::string(version) +
        "\nprovider_abi=1\n"
        "minimum_mosaic_abi=1\n"
        "bootstrap=false\n"
        "auto_update=false\n"
        "depends=org.mosaic.runtime.curl\n"
        "commands=node,nodejs,npm,npx\n"
        "[[artifact]]\n"
        "platform=ios\n"
        "arch=arm64\n"
        "url=https://runtime.example/node.pkg\n"
        "sha256=0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\n"
        "entry=lib/NodeProvider.dylib\n"
        "symbol=mosaic_runtime_provider_v1\n"
        "size=1024\n";
}

std::string supportManifest(std::string_view version) {
    return std::string(
        "schema=1\n"
        "id=org.mosaic.compat.qt-appkit\n"
        "name=Qt AppKit Compatibility\n"
        "summary=Hot-loadable AppKit and Qt compatibility metadata.\n"
        "kind=custom\n"
        "category=utility\n"
        "payload=compatibility-pack\n"
        "audience=all\n"
        "channel=stable\n"
        "version=") + std::string(version) +
        "\nprovider_abi=1\n"
        "minimum_mosaic_abi=2\n"
        "bootstrap=false\n"
        "auto_update=true\n"
        "depends=\n"
        "commands=\n"
        "[[artifact]]\n"
        "platform=ios\n"
        "arch=arm64\n"
        "url=https://runtime.example/qt-appkit.zip\n"
        "sha256=abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789\n"
        "entry=Compatibility/qt-appkit.mosaicpack\n"
        "size=4096\n";
}
}  // namespace

int main() {
    RuntimePackageManifest parsed;
    require(static_cast<bool>(parseRuntimePackageManifest(manifest("24.20.0"), parsed)),
            "parse valid runtime manifest");
    require(parsed.packageID == "org.mosaic.runtime.node", "package id");
    require(parsed.displayName == "Node.js" &&
                parsed.summary == "JavaScript runtime with npm and npx.",
            "package display metadata");
    require(parsed.category == RuntimePackageCategory::Runtime, "package category");
    require(parsed.payload == RuntimePackagePayload::NativeProvider,
            "legacy provider manifest defaults to executable payload");
    require(parsed.audience == RuntimePackageAudience::Developer, "package audience");
    require(!parsed.bootstrapRequired && !parsed.autoUpdate, "package install policy");
    require(parsed.dependencies == std::vector<std::string>{"org.mosaic.runtime.curl"},
            "package dependencies");
    require(parsed.commands.size() == 4 && parsed.commands[2] == "npm", "command aliases");
    const auto artifact = selectRuntimeArtifact(parsed, "ios", "arm64");
    require(artifact.has_value() && artifact->entryLibrary == "lib/NodeProvider.dylib",
            "select exact platform artifact");
    require(!selectRuntimeArtifact(parsed, "ios", "x86_64").has_value(),
            "do not fall back across architecture");

    RuntimePackageManifest support;
    require(static_cast<bool>(parseRuntimePackageManifest(supportManifest("1.0.0"), support)),
            "parse data-only compatibility package");
    require(support.payload == RuntimePackagePayload::CompatibilityPack,
            "compatibility payload identity");
    require(support.commands.empty(), "compatibility payload requires no executable commands");
    require(support.artifacts.size() == 1 &&
                support.artifacts[0].entryLibrary == "Compatibility/qt-appkit.mosaicpack",
            "compatibility payload keeps mosaicpack entry");

    std::string invalidSupportEntry = supportManifest("1.0.0");
    const auto supportEntryAt = invalidSupportEntry.find("entry=Compatibility/qt-appkit.mosaicpack");
    invalidSupportEntry.replace(supportEntryAt,
                                std::string("entry=Compatibility/qt-appkit.mosaicpack").size(),
                                "entry=Compatibility/qt-appkit.dylib");
    RuntimePackageManifest invalid;
    require(!static_cast<bool>(parseRuntimePackageManifest(invalidSupportEntry, invalid)),
            "compatibility payload rejects executable-looking entry");

    std::string bootstrapSupport = supportManifest("1.0.0");
    const auto bootstrapAt = bootstrapSupport.find("bootstrap=false");
    bootstrapSupport.replace(bootstrapAt, std::string("bootstrap=false").size(), "bootstrap=true");
    require(!static_cast<bool>(parseRuntimePackageManifest(bootstrapSupport, invalid)),
            "compatibility payload cannot satisfy executable bootstrap");

    RuntimePackageManifest legacyAudience;
    require(static_cast<bool>(parseRuntimePackageManifest(manifest("24.20.0", false, false), legacyAudience)),
            "parse package created before onboarding/display metadata");
    require(legacyAudience.audience == RuntimePackageAudience::All,
            "legacy package defaults to all audience");
    require(legacyAudience.displayName.empty() && legacyAudience.summary.empty(),
            "legacy package accepts missing display metadata");

    std::string canonical;
    require(static_cast<bool>(serializeRuntimePackageManifest(parsed, canonical)),
            "serialize canonical manifest");
    RuntimePackageManifest roundTrip;
    require(static_cast<bool>(parseRuntimePackageManifest(canonical, roundTrip)),
            "parse serialized manifest");
    require(roundTrip.packageID == parsed.packageID && roundTrip.version == parsed.version &&
                roundTrip.displayName == parsed.displayName && roundTrip.summary == parsed.summary &&
                roundTrip.commands == parsed.commands && roundTrip.dependencies == parsed.dependencies &&
                roundTrip.category == parsed.category && roundTrip.payload == parsed.payload &&
                roundTrip.audience == parsed.audience && roundTrip.artifacts.size() == 1 &&
                roundTrip.artifacts[0].size == 1024,
            "manifest round trip retains package metadata");

    std::string supportCanonical;
    require(static_cast<bool>(serializeRuntimePackageManifest(support, supportCanonical)) &&
                supportCanonical.find("payload=compatibility-pack") != std::string::npos,
            "canonical support manifest persists payload type");

    require(compareRuntimeVersions("24.20.0", "24.19.0") > 0, "numeric version ordering");
    require(compareRuntimeVersions("26.8.1", "24.20.0") > 0, "major version ordering");
    require(compareRuntimeVersions("1.4.0-rc1", "1.4.0") < 0, "prerelease below stable");

    std::string escaped = manifest("24.20.0");
    const auto at = escaped.find("entry=lib/NodeProvider.dylib");
    escaped.replace(at, std::string("entry=lib/NodeProvider.dylib").size(), "entry=../evil.dylib");
    require(!static_cast<bool>(parseRuntimePackageManifest(escaped, invalid)),
            "reject entry traversal");

    std::string invalidAudience = manifest("24.20.0");
    const auto audienceAt = invalidAudience.find("audience=developer");
    invalidAudience.replace(audienceAt, std::string("audience=developer").size(),
                            "audience=unknown");
    require(!static_cast<bool>(parseRuntimePackageManifest(invalidAudience, invalid)),
            "reject unknown onboarding audience");

    std::string invalidDisplay = manifest("24.20.0");
    const auto summaryAt = invalidDisplay.find("summary=JavaScript runtime with npm and npx.");
    invalidDisplay.replace(summaryAt,
                           std::string("summary=JavaScript runtime with npm and npx.").size(),
                           "summary=bad\rvalue");
    require(!static_cast<bool>(parseRuntimePackageManifest(invalidDisplay, invalid)),
            "reject unsafe display metadata");

    std::string selfDependency = manifest("24.20.0");
    const auto dependencyAt = selfDependency.find("depends=org.mosaic.runtime.curl");
    selfDependency.replace(dependencyAt, std::string("depends=org.mosaic.runtime.curl").size(),
                           "depends=org.mosaic.runtime.node");
    require(!static_cast<bool>(parseRuntimePackageManifest(selfDependency, invalid)),
            "reject self dependency");

    const fs::path root = fs::temp_directory_path() / "mosaic-runtime-package-test";
    std::error_code ec;
    fs::remove_all(root, ec);
    RuntimePackageStore store(root);
    require(static_cast<bool>(store.prepare()), "prepare package store");

    auto stage = store.createStagingPath(parsed.packageID, parsed.version);
    fs::create_directories(stage / "lib", ec);
    require(!ec, "create first staging directory");
    std::ofstream(stage / "lib/NodeProvider.dylib") << "verified-test-provider";

    const fs::path manifestVictim = root / "manifest-victim";
    std::ofstream(manifestVictim) << "victim-must-survive";
    fs::create_symlink(manifestVictim, stage / "mosaic.runtime.manifest", ec);
    require(!ec, "plant staged manifest symlink");
    require(static_cast<bool>(store.installVerified(parsed, stage)), "finalize verified v1");
    std::ifstream victimInput(manifestVictim);
    std::string victimContents;
    victimInput >> victimContents;
    require(victimContents == "victim-must-survive",
            "staged manifest symlink cannot overwrite an external file");
    require(fs::is_regular_file(store.packageVersionRoot(parsed.packageID, parsed.version) /
                                "mosaic.runtime.manifest"),
            "installed version persists canonical manifest");
    require(static_cast<bool>(store.activate(parsed.packageID, parsed.version)), "activate v1");
    require(store.activeVersion(parsed.packageID) == std::optional<std::string>("24.20.0"),
            "active pointer v1");
    require(store.packageIDs() == std::vector<std::string>{parsed.packageID},
            "active package discovery");
    RuntimePackageManifest active;
    require(static_cast<bool>(store.activeManifest(parsed.packageID, active)) &&
                active.version == "24.20.0" && active.commands[3] == "npx" &&
                active.dependencies == parsed.dependencies && active.audience == parsed.audience &&
                active.displayName == parsed.displayName &&
                active.payload == RuntimePackagePayload::NativeProvider,
            "active manifest reload after installation");

    RuntimePackageManifest second;
    require(static_cast<bool>(parseRuntimePackageManifest(manifest("24.21.0"), second)),
            "parse second version");
    stage = store.createStagingPath(second.packageID, second.version);
    fs::create_directories(stage / "lib", ec);
    require(!ec, "create second staging directory");
    std::ofstream(stage / "lib/NodeProvider.dylib") << "verified-test-provider-v2";
    require(static_cast<bool>(store.installVerified(second, stage)), "finalize verified v2");
    require(static_cast<bool>(store.activate(second.packageID, second.version)), "activate v2");
    require(store.activeVersion(second.packageID) == std::optional<std::string>("24.21.0"),
            "active pointer v2");
    require(store.previousVersion(second.packageID) == std::optional<std::string>("24.20.0"),
            "previous pointer retained");
    require(static_cast<bool>(store.rollback(second.packageID)), "rollback succeeds");
    require(store.activeVersion(second.packageID) == std::optional<std::string>("24.20.0"),
            "rollback restores previous version");
    require(static_cast<bool>(store.activeManifest(second.packageID, active)) &&
                active.version == "24.20.0",
            "rollback switches manifest and package atomically");

    stage = store.createStagingPath(parsed.packageID, parsed.version);
    fs::create_directories(stage / "lib", ec);
    require(!ec, "create repair staging directory");
    std::ofstream(stage / "lib/NodeProvider.dylib") << "repaired-provider";
    require(static_cast<bool>(store.installVerified(parsed, stage, true)),
            "replace a broken equal-version package during repair");
    std::ifstream repaired(store.packageVersionRoot(parsed.packageID, parsed.version) /
                           "lib/NodeProvider.dylib");
    std::string repairedContents;
    repaired >> repairedContents;
    require(repairedContents == "repaired-provider", "repaired package replaces prior version");

    const fs::path foreign = root / "foreign";
    fs::create_directories(foreign, ec);
    require(!static_cast<bool>(store.installVerified(second, foreign)),
            "reject foreign staging roots");

    RuntimePackageManifest symlinked;
    require(static_cast<bool>(parseRuntimePackageManifest(manifest("24.22.0"), symlinked)),
            "parse symlink staging version");
    const fs::path externalProvider = root / "external-provider.dylib";
    std::ofstream(externalProvider) << "external-unverified-provider";
    auto symlinkStage = store.createStagingPath(symlinked.packageID, symlinked.version);
    fs::create_directories(symlinkStage / "lib", ec);
    require(!ec, "create symlink staging directory");
    fs::create_symlink(externalProvider, symlinkStage / "lib/NodeProvider.dylib", ec);
    require(!ec, "plant escaping provider symlink");
    require(!static_cast<bool>(store.installVerified(symlinked, symlinkStage)),
            "reject staged artifacts that escape through symlinks");

    RuntimePackageManifest redirectedPackage;
    require(static_cast<bool>(parseRuntimePackageManifest(manifest("24.23.0"), redirectedPackage)),
            "parse redirected package version");
    auto redirectedStage = store.createStagingPath(redirectedPackage.packageID, redirectedPackage.version);
    fs::create_directories(redirectedStage / "lib", ec);
    require(!ec, "create redirected staging directory");
    std::ofstream(redirectedStage / "lib/NodeProvider.dylib") << "redirected-provider";
    const fs::path outsidePackageRoot = fs::temp_directory_path() / "mosaic-runtime-package-outside";
    fs::remove_all(outsidePackageRoot, ec);
    fs::create_directories(outsidePackageRoot, ec);
    fs::remove_all(root / redirectedPackage.packageID, ec);
    fs::create_directory_symlink(outsidePackageRoot, root / redirectedPackage.packageID, ec);
    require(!ec, "plant runtime package-root symlink");
    require(!static_cast<bool>(store.installVerified(redirectedPackage, redirectedStage)),
            "reject package installation through redirected package root");
    require(!fs::exists(outsidePackageRoot / "versions" / redirectedPackage.version),
            "runtime package install cannot escape store through package-root symlink");
    fs::remove_all(outsidePackageRoot, ec);

    fs::remove_all(root, ec);
    std::cout << "runtime package/update tests passed\n";
    return 0;
}
