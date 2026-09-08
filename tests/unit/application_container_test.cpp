/*
 * Mosaic — persistent application container tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/ApplicationContainer.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "application container failure: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::process;
    namespace fs = std::filesystem;

    const fs::path root = fs::temp_directory_path() / "mosaic-container-contract";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::create_directories(root, ignored);

    ApplicationContainer container;
    ApplicationContainerConfig config;
    config.storageRoot = root.string();
    config.appKey = "com.example.Editor";
    require(static_cast<bool>(ApplicationContainer::open(config, container)),
            "valid app identity creates a versioned container");

    const auto& layout = container.layout();
    require(fs::is_directory(layout.documents) && fs::is_directory(layout.applicationSupport) &&
                fs::is_directory(layout.preferences) && fs::is_directory(layout.caches) &&
                fs::is_directory(layout.temporary),
            "standard macOS user-data directories are materialized");
    require(layout.home != layout.caches && layout.home != layout.temporary &&
                layout.caches != layout.temporary,
            "writable sandbox roots remain physically disjoint");

    std::string translated;
    require(static_cast<bool>(container.translateGuestPath(
                "/Users/mosaic/Documents/note.txt", translated)) &&
                translated == (fs::path(layout.documents) / "note.txt").string(),
            "guest Documents path maps into persistent app data");
    require(static_cast<bool>(container.translateGuestPath(
                "/Users/mosaic/Library/Caches/thumbs/item", translated)) &&
                translated == (fs::path(layout.caches) / "thumbs/item").string(),
            "guest caches map to the isolated cache root");
    require(static_cast<bool>(container.translateGuestPath("/tmp/session.tmp", translated)) &&
                translated == (fs::path(layout.temporary) / "session.tmp").string(),
            "guest temporary files map to the isolated temporary root");
    require(!static_cast<bool>(container.translateGuestPath(
                "/Users/mosaic/Documents/../../escape", translated)),
            "parent traversal is rejected before normalization");
    require(!static_cast<bool>(container.translateGuestPath("/etc/passwd", translated)),
            "container translator does not claim system paths");

    SandboxPolicy sandbox;
    const fs::path bundleRoot = fs::temp_directory_path() / "MosaicBundle.app";
    require(static_cast<bool>(sandbox.configure(container.sandboxRoots(bundleRoot.string()))),
            "container produces a strict sandbox policy with disjoint writable roots");
    require(sandbox.allows((fs::path(layout.documents) / "note.txt").string(), SandboxAccess::Write),
            "persistent app data is writable");
    require(sandbox.allows((fs::path(layout.caches) / "thumb").string(), SandboxAccess::Write),
            "cache root is writable");
    require(!sandbox.allows((root / "other-app/private").string(), SandboxAccess::Read),
            "sibling application data remains inaccessible");

    const fs::path sharedWorkspace = root / "shared-workspace";
    fs::create_directories(sharedWorkspace, ignored);
    SandboxPolicy workspaceSandbox;
    require(static_cast<bool>(workspaceSandbox.configure(
                container.sandboxRoots(bundleRoot.string(), {}, {},
                                       {sharedWorkspace.string()}))) &&
                workspaceSandbox.allows((sharedWorkspace / "project.txt").string(),
                                        SandboxAccess::Write),
            "container policy can grant an explicit shared writable workspace");

    const auto environment = container.guestEnvironment();
    require(environment.at("HOME") == "/Users/mosaic" && environment.at("TMPDIR") == "/tmp",
            "guest environment exposes virtual macOS paths rather than host paths");

    ApplicationContainer invalid;
    ApplicationContainerConfig invalidConfig = config;
    invalidConfig.appKey = "../escape";
    require(!static_cast<bool>(ApplicationContainer::open(invalidConfig, invalid)),
            "unsafe application identities cannot influence host paths");

    fs::remove_all(root, ignored);
    std::cout << "mosaic application container tests passed\n";
    return 0;
}
