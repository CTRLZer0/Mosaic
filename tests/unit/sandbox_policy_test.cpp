/*
 * Mosaic — sandbox policy tests.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/process/SandboxPolicy.h>

#include <algorithm>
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

mosaic::process::SandboxRoots validRoots() {
    mosaic::process::SandboxRoots roots;
    roots.bundleRoot = "/container/Apps/com.example.Editor/Guest.app/";
    roots.dataRoot = "/container/Data/com.example.Editor";
    roots.cacheRoot = "/container/Caches/com.example.Editor";
    roots.temporaryRoot = "/container/Tmp/com.example.Editor";
    roots.readOnlyRoots = {"/System/Library", "/usr/lib", "/runtime/Frameworks"};
    roots.readWriteRoots = {"/shared/Workspace"};
    roots.executableRoots = {"/runtime/Frameworks", "/runtime/Tools", "/usr/lib"};
    return roots;
}

} // namespace

int main() {
    using namespace mosaic::process;

    SandboxPolicy sandbox;
    require(static_cast<bool>(sandbox.configure(validRoots())), "strict sandbox configures");
    require(sandbox.allows("/container/Apps/com.example.Editor/Guest.app/Contents/MacOS/editor",
                           SandboxAccess::Execute),
            "guest executable is allowed");
    require(
        sandbox.allows("/container/Apps/com.example.Editor/Guest.app/Contents/Resources/icon.icns",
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
    require(sandbox.allows("/System", SandboxAccess::Metadata),
            "metadata traversal of an allowed descendant root is permitted");
    require(!sandbox.allows("/System", SandboxAccess::Read),
            "metadata traversal does not widen ancestor content reads");
    require(sandbox.allows("/runtime/Tools/helper", SandboxAccess::Read),
            "explicit executable roots are also readable");
    require(sandbox.allows("/shared/Workspace/project/file", SandboxAccess::Write),
            "explicit shared workspace grants can be writable");
    require(!sandbox.allows("/container/Apps/com.example.Other/Guest.app/secret.txt",
                            SandboxAccess::Read),
            "sibling application is isolated");
    require(!sandbox.allows("/container/Apps/com.example.Editor2/secret.txt", SandboxAccess::Read),
            "prefix collisions do not bypass root boundaries");
    require(!sandbox.allows("/container/Data/com.example.Editor/../com.example.Other/secret.txt",
                            SandboxAccess::Read),
            "path traversal is rejected before prefix matching");
    require(
        !sandbox.allows("/container/Data/com.example.Editor/./config.json", SandboxAccess::Read),
        "non-canonical dot components are rejected");

    auto darwinAliases = validRoots();
    darwinAliases.dataRoot = "/private/var/mobile/Containers/Data/Application/Editor";
    SandboxPolicy aliasPolicy;
    require(static_cast<bool>(aliasPolicy.configure(std::move(darwinAliases))) &&
                aliasPolicy.allows("/var/mobile/Containers/Data/Application/Editor/config.json",
                                   SandboxAccess::Write),
            "Darwin /private aliases compare as the same namespace");
    require(
        sandbox.allowsResolvedSymlink(
            "/container/Apps/com.example.Editor/Guest.app/Contents/Frameworks/Foo.framework/Foo",
            "/container/Apps/com.example.Editor/Guest.app/Contents/Frameworks/Foo.framework/"
            "Versions/A/Foo"),
        "in-bundle symlink target is accepted");
    require(!sandbox.allowsResolvedSymlink("/container/Apps/com.example.Editor/Guest.app/escape",
                                           "/container/Apps/com.example.Other/Guest.app/secret"),
            "escaping symlink is rejected during staging");

    SandboxPolicy invalidPolicy;
    auto overlapping = validRoots();
    overlapping.dataRoot = "/container/Apps/com.example.Editor";
    require(!static_cast<bool>(invalidPolicy.configure(std::move(overlapping))),
            "writable roots cannot encompass the immutable bundle");

    auto broadRead = validRoots();
    broadRead.readOnlyRoots.push_back("/container");
    require(!static_cast<bool>(invalidPolicy.configure(std::move(broadRead))),
            "broad shared read roots cannot encompass private app roots");

    auto executableData = validRoots();
    executableData.executableRoots.push_back("/container/Data");
    require(!static_cast<bool>(invalidPolicy.configure(std::move(executableData))),
            "writable guest storage cannot overlap executable roots");

    auto rootWrite = validRoots();
    rootWrite.cacheRoot = "/";
    require(!static_cast<bool>(invalidPolicy.configure(std::move(rootWrite))),
            "filesystem root cannot become writable");

    auto overlappingSharedWrite = validRoots();
    overlappingSharedWrite.readWriteRoots.push_back("/container/Data/com.example.Editor/Shared");
    require(!static_cast<bool>(invalidPolicy.configure(std::move(overlappingSharedWrite))),
            "shared writable grants cannot overlap private writable roots");

    SandboxPolicy compatible(SandboxMode::Compatible);
    auto compatibleRoots = validRoots();
    compatibleRoots.readOnlyRoots.erase(std::remove(compatibleRoots.readOnlyRoots.begin(),
                                                    compatibleRoots.readOnlyRoots.end(),
                                                    "/usr/lib"),
                                        compatibleRoots.readOnlyRoots.end());
    require(static_cast<bool>(compatible.configure(std::move(compatibleRoots))) &&
                compatible.allows("/usr/share/zoneinfo/UTC", SandboxAccess::Read),
            "compatible mode exposes vetted immutable platform data");

    SandboxPolicy audit(SandboxMode::Audit);
    require(
        static_cast<bool>(audit.configure(validRoots())) &&
            !audit.wouldAllow("/container/Apps/com.example.Other/secret", SandboxAccess::Read) &&
            audit.allows("/container/Apps/com.example.Other/secret", SandboxAccess::Read),
        "audit mode records policy misses without blocking compatibility");

    sandbox.setMode(SandboxMode::Disabled);
    require(sandbox.allows("/container/Apps/com.example.Other/Guest.app/secret.txt",
                           SandboxAccess::Read),
            "developer opt-out disables policy checks");

    std::cout << "mosaic sandbox policy tests passed\n";
    return 0;
}
