/*
 * Mosaic — POSIX installer compatibility tests.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: Regression coverage for command forms used by real shell installers.
 */
#include <mosaic/process/CommandRuntime.h>

#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
using mosaic::process::CommandEnvironment;
using mosaic::process::CommandRuntime;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "installer-compatibility test failed: " << message << '\n';
        std::abort();
    }
}
}

int main() {
    const fs::path root = fs::temp_directory_path() / "mosaic-installer-compatibility";
    std::error_code error;
    fs::remove_all(root, error);
    fs::create_directories(root / "workspace", error);
    require(!error, "create sandbox");

    CommandEnvironment environment;
    environment.root = root;
    environment.cwd = root / "workspace";
    environment.variables = {
        {"HOME", "/"},
        {"PATH", "/usr/bin:/bin"},
    };
    CommandRuntime runtime;

    auto result = runtime.run(
        "printf '1.2.3-beta.4\\n' | grep -Eq '^[0-9]+\\.[0-9]+\\.[0-9]+(-beta(\\.[0-9]+)?)?$'",
        environment);
    require(result.exitCode == 0, "grep -Eq extended expression");

    result = runtime.run("printf 'alpha[beta]\\n' | grep -F '[beta]'", environment);
    require(result.exitCode == 0 && result.stdoutText == "alpha[beta]\n",
            "grep -F fixed string");

    result = runtime.run("date +%s", environment);
    require(result.exitCode == 0 && !result.stdoutText.empty(), "date +%s succeeds");
    std::string epoch = result.stdoutText;
    if (!epoch.empty() && epoch.back() == '\n') epoch.pop_back();
    long long epochValue = 0;
    const auto parsed = std::from_chars(epoch.data(), epoch.data() + epoch.size(), epochValue);
    require(parsed.ec == std::errc{} && parsed.ptr == epoch.data() + epoch.size() && epochValue > 0,
            "date +%s is numeric epoch");

    result = runtime.run(
        "printf one > one && printf two > two && "
        "ln -sf one current && ln -sf two pending && mv -Tf pending current && readlink current",
        environment);
    require(result.exitCode == 0 && result.stdoutText == "two\n",
            "mv -Tf atomically replaces symlink leaf");

    result = runtime.run("ln -sf one pending && mv -hf pending current && readlink current", environment);
    require(result.exitCode == 0 && result.stdoutText == "one\n",
            "mv -hf BSD-compatible symlink replacement");

    result = runtime.run("printf old > visible && printf new > replacement && mv -f replacement visible && cat visible",
                         environment);
    require(result.exitCode == 0 && result.stdoutText == "new", "mv -f replaces regular file");

    result = runtime.run("command -v sh grep date", environment);
    require(result.exitCode == 0 &&
            result.stdoutText == "/usr/bin/sh\n/usr/bin/grep\n/usr/bin/date\n",
            "command -v supports broker-style multi-name lookup");

    fs::remove_all(root, error);
    std::cout << "installer compatibility tests passed\n";
    return 0;
}
