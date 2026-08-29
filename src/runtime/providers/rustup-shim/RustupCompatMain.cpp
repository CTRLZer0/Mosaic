/*
 * Mosaic — rustup compatibility frontend.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: rustup-compatible control surface for Mosaic-managed signed Rust toolchains.
 * Changelog:
 * - 2026-08-29: execute rustup run targets through virtual posix_spawn/waitpid.
 * - 2026-08-29: initial stable-channel frontend.
 */
#include <cstring>
#include <filesystem>
#include <iostream>
#include <spawn.h>
#include <string>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

#ifndef MOSAIC_RUSTUP_COMPAT_VERSION
#define MOSAIC_RUSTUP_COMPAT_VERSION "1.29.0"
#endif
#ifndef MOSAIC_RUST_TOOLCHAIN_VERSION
#define MOSAIC_RUST_TOOLCHAIN_VERSION "0.0.0"
#endif

namespace {
std::filesystem::path binDirectory(const char* argv0) {
    std::error_code ec;
    const auto path = std::filesystem::weakly_canonical(argv0 != nullptr ? argv0 : "rustup", ec);
    return ec ? std::filesystem::current_path() : path.parent_path();
}

int runSibling(const std::filesystem::path& bin, int argc, char** argv, int firstArgument) {
    if (firstArgument >= argc) return 1;
    const std::string command = argv[firstArgument];
    const auto executable = bin / command;
    std::vector<char*> child;
    child.reserve(static_cast<size_t>(argc - firstArgument + 1));
    std::string executableStorage = executable.string();
    child.push_back(executableStorage.data());
    for (int index = firstArgument + 1; index < argc; ++index) child.push_back(argv[index]);
    child.push_back(nullptr);

    pid_t pid = 0;
    const int spawnStatus = posix_spawn(&pid, executableStorage.c_str(), nullptr, nullptr,
                                        child.data(), environ);
    if (spawnStatus != 0) {
        std::cerr << "rustup: failed to start " << command << ": "
                  << std::strerror(spawnStatus) << '\n';
        return 1;
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        perror("rustup waitpid");
        return 1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}
}  // namespace

int main(int argc, char** argv) {
    const auto bin = binDirectory(argc > 0 ? argv[0] : nullptr);
    if (argc <= 1 || std::string_view(argv[1]) == "show") {
        if (argc > 2 && std::string_view(argv[2]) == "active-toolchain") {
            std::cout << "stable-aarch64-apple-darwin (default)\n";
            return 0;
        }
        std::cout << "Default host: aarch64-apple-darwin\n"
                  << "rustup home: managed by Mosaic\n\n"
                  << "installed toolchains\n--------------------\n"
                  << "stable-aarch64-apple-darwin (active, default)\n";
        return 0;
    }
    const std::string command = argv[1];
    if (command == "--version" || command == "-V") {
        std::cout << "rustup " << MOSAIC_RUSTUP_COMPAT_VERSION
                  << " (Mosaic package-managed)\n"
                  << "rustc " << MOSAIC_RUST_TOOLCHAIN_VERSION << "\n";
        return 0;
    }
    if (command == "toolchain" && argc > 2 && std::string_view(argv[2]) == "list") {
        std::cout << "stable-aarch64-apple-darwin (active, default)\n";
        return 0;
    }
    if (command == "default") {
        if (argc == 2 || std::string_view(argv[2]) == "stable" ||
            std::string_view(argv[2]) == "stable-aarch64-apple-darwin") {
            std::cout << "info: using existing install for 'stable-aarch64-apple-darwin'\n"
                      << "info: default toolchain set to 'stable-aarch64-apple-darwin'\n";
            return 0;
        }
        std::cerr << "rustup: only the Mosaic-managed stable toolchain is installed\n";
        return 1;
    }
    if (command == "which" && argc > 2) {
        const auto candidate = bin / argv[2];
        if (std::filesystem::exists(candidate)) {
            std::cout << candidate.string() << '\n';
            return 0;
        }
        std::cerr << "error: not a tool in the active toolchain: '" << argv[2] << "'\n";
        return 1;
    }
    if (command == "run" && argc > 3) {
        const std::string_view channel(argv[2]);
        if (channel != "stable" && channel != "stable-aarch64-apple-darwin") {
            std::cerr << "error: toolchain '" << channel << "' is not installed\n";
            return 1;
        }
        return runSibling(bin, argc, argv, 3);
    }
    if (command == "update" || command == "check") {
        std::cout << "info: Rust updates are managed automatically by Mosaic Toolchains\n"
                  << "info: active rustc version " << MOSAIC_RUST_TOOLCHAIN_VERSION << "\n";
        return 0;
    }
    std::cerr << "rustup: command '" << command
              << "' is not supported by the Mosaic-managed frontend\n";
    return 1;
}
