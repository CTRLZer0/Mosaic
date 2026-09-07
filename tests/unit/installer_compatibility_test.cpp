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

    result = runtime.run(
        "mkdir -p /opt/tool/bin /.local/bin && printf '#!/bin/sh\n' > /opt/tool/bin/tool && "
        "chmod 755 /opt/tool/bin/tool && ln -sf /opt/tool/bin/tool /.local/bin/tool",
        environment);
    require(result.exitCode == 0, "absolute guest symlink can be published in user bin");
    require(fs::is_symlink(fs::symlink_status(root / ".local/bin/tool")),
            "user-bin publication is a real symlink");
    require(fs::is_regular_file(fs::status(root / ".local/bin/tool")),
            "absolute guest symlink resolves inside VFS");
    environment.variables["PATH"] = "/.local/bin:/usr/bin:/bin";
    result = runtime.run("command -v tool", environment);
    require(result.exitCode == 0 && result.stdoutText == "/opt/tool/bin/tool\n",
            "PATH resolves executable through absolute guest symlink");

    result = runtime.run("printf '#!/bin/sh\n' > /workspace/symbolic-tool && chmod +x /workspace/symbolic-tool", environment);
    require(result.exitCode == 0, "chmod +x symbolic mode is accepted");
    const auto symbolicPerms = fs::status(root / "workspace/symbolic-tool").permissions();
    require((symbolicPerms & fs::perms::owner_exec) != fs::perms::none &&
            (symbolicPerms & fs::perms::group_exec) != fs::perms::none &&
            (symbolicPerms & fs::perms::others_exec) != fs::perms::none,
            "chmod +x applies execute bits to all classes");

    result = runtime.run("mkfifo /workspace/install-progress.fifo", environment);
    require(result.exitCode == 0, "mkfifo creates installer progress channel");
    require(fs::is_fifo(fs::symlink_status(root / "workspace/install-progress.fifo")),
            "mkfifo creates a real FIFO inside the VFS");
    result = runtime.run("rm /workspace/install-progress.fifo", environment);
    require(result.exitCode == 0, "FIFO can be removed normally");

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
