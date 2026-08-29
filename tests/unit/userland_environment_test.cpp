/*
 * Mosaic — persistent userland environment tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/runtime/UserlandEnvironment.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>

namespace fs = std::filesystem;
using mosaic::process::CommandEnvironment;
using mosaic::runtime::UserlandEnvironmentProfile;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "userland-environment test failed: " << message << '\n';
        std::abort();
    }
}
}

int main() {
    const fs::path root = fs::temp_directory_path() / "mosaic-userland-environment-test";
    std::error_code ec;
    fs::remove_all(root, ec);

    UserlandEnvironmentProfile profile(root, "admin");
    require(static_cast<bool>(profile.prepare()), "prepare profile");
    CommandEnvironment first;
    require(static_cast<bool>(profile.load(first)), "load defaults");
    require(first.variables["HOME"] == "/home/admin", "virtual HOME");
    require(first.variables["PATH"].find("/home/admin/.local/bin") != std::string::npos,
            "local bin is on PATH");
    require(first.variables["PATH"].find("/home/admin/.local/npm/bin") != std::string::npos,
            "npm prefix bin is on PATH");
    require(first.variables["PATH"].find("/home/admin/.local/python/bin") != std::string::npos,
            "python user bin is on PATH");
    require(fs::is_directory(root / "home/admin/.local/bin"), "local bin exists");

    first.variables["OPENAI_API_KEY"] = "test-value";
    first.variables["CUSTOM_PATH_FRAGMENT"] = "/work/tools";
    first.variables["PWD"] = "/must-not-persist";
    first.variables["MOSAIC_RUNNER_SECRET"] = "must-not-persist";
    require(static_cast<bool>(profile.save(first)), "save exported variables");

    CommandEnvironment second;
    require(static_cast<bool>(profile.load(second)), "reload profile");
    require(second.variables["OPENAI_API_KEY"] == "test-value", "user export persists");
    require(second.variables["CUSTOM_PATH_FRAGMENT"] == "/work/tools", "custom variable persists");
    require(second.variables["PWD"] == "/home/admin", "PWD regenerated from capability root");
    require(!second.variables.contains("MOSAIC_RUNNER_SECRET"), "runner internals do not persist");

    fs::remove_all(root, ec);
    std::cout << "userland environment tests passed\n";
    return 0;
}
