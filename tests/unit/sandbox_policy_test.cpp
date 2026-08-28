/*
 * Mosaic — sandbox policy tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/SandboxPolicy.h>

#include <cstdlib>
#include <iostream>
#include <utility>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "sandbox policy failure: " << message << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    using namespace mosaic::process;

    SandboxPolicy sandbox;
    SandboxRoots roots;
    roots.bundleRoot = "/container/Apps/com.example.Editor/Guest.app/";
    roots.dataRoot = "/container/Data/com.example.Editor";
    roots.cacheRoot = "/container/Caches/com.example.Editor";
    roots.temporaryRoot = "/container/Tmp/com.example.Editor";
    roots.readOnlyRoots = {"/System/Library", "/usr/lib", "/runtime/Frameworks"};
    roots.executableRoots = {"/runtime/Frameworks", "/usr/lib"};

    require(static_cast<bool>(sandbox.configure(std::move(roots))),
            "strict sandbox configures");
    require(sandbox.allows("/container/Apps/com.example.Editor/Guest.app/Contents/MacOS/editor",
                           SandboxAccess::Execute),
            "guest executable is allowed");
    require(sandbox.allows("/container/Apps/com.example.Editor/Guest.app/Contents/Resources/icon.icns",
                           SandboxAccess::Read),
            "bundle resources are readable");
    require(!sandbox.allows("/container/Apps/com.example.Editor/Guest.app/Contents/Info.plist",
                            SandboxAccess::Write),
            "bundle is immutable to the guest");
    require(sandbox.allows("/container/Data/com.example.Editor/config.json", SandboxAccess::Write),
            "private data root is writable");
    require(sandbox.allows("/System/Library/Frameworks/Foundation.framework/Foundation",
                           SandboxAccess::Read),
            "system frameworks are readable");
    require(!sandbox.allows("/System/Library/Frameworks/Foundation.framework/Foundation",
                            SandboxAccess::Write),
            "system frameworks are not writable");
    require(!sandbox.allows("/container/Apps/com.example.Other/Guest.app/secret.txt",
                            SandboxAccess::Read),
            "sibling application is isolated");
    require(!sandbox.allows("/container/Apps/com.example.Editor2/secret.txt",
                            SandboxAccess::Read),
            "prefix collisions do not bypass root boundaries");
    require(!sandbox.allows("/container/Data/com.example.Editor/../com.example.Other/secret.txt",
                            SandboxAccess::Read),
            "path traversal is rejected before prefix matching");
    require(sandbox.allowsResolvedSymlink(
                "/container/Apps/com.example.Editor/Guest.app/Contents/Frameworks/Foo.framework/Foo",
                "/container/Apps/com.example.Editor/Guest.app/Contents/Frameworks/Foo.framework/Versions/A/Foo"),
            "in-bundle symlink target is accepted");
    require(!sandbox.allowsResolvedSymlink(
                "/container/Apps/com.example.Editor/Guest.app/escape",
                "/container/Apps/com.example.Other/Guest.app/secret"),
            "escaping symlink is rejected during staging");

    sandbox.setMode(SandboxMode::Disabled);
    require(sandbox.allows("/container/Apps/com.example.Other/Guest.app/secret.txt",
                           SandboxAccess::Read),
            "developer opt-out disables policy checks");

    std::cout << "mosaic sandbox policy tests passed\n";
    return 0;
}
