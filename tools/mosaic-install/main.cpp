/*
 * Mosaic — mosaic-install: install foreign application packages like native apps.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Double-clicking a .xip/.dmg/.pkg (after `mosaic-install --register`) runs
 * `mosaic-install --install <file>`: the package is unpacked by Mosaic's own
 * extractors into the per-user application library, and on Windows the app
 * gets a Start menu entry, an "Installed apps" uninstall entry and its icon.
 * Start menu entries call back into `--launch <bundle-id>`, which starts the
 * application through mosaic-run.
 */
#include <mosaic/installer/ApplicationInstaller.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#if defined(_WIN32)
#include "WindowsShellIntegration.h"
#endif

namespace {

namespace fs = std::filesystem;
using mosaic::installer::ApplicationLibrary;
using mosaic::installer::InstallReceipt;

fs::path fromUtf8(std::string_view text) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

std::string toUtf8(const fs::path& path) {
    const auto text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

std::optional<std::string> environment(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) return std::nullopt;
    std::string out(value);
    std::free(value);
    return out.empty() ? std::nullopt : std::optional<std::string>(out);
#else
    const char* value = std::getenv(name);
    if (!value || !*value) return std::nullopt;
    return std::string(value);
#endif
}

fs::path executablePath(const char* argv0) {
#if defined(_WIN32)
    (void)argv0;
    return mosaic::install::windows::currentExecutable();
#else
    std::error_code error;
    auto self = fs::read_symlink("/proc/self/exe", error);
    return error ? fs::absolute(argv0) : self;
#endif
}

fs::path defaultLibraryRoot() {
    if (auto home = environment("MOSAIC_HOME")) return fromUtf8(*home);
#if defined(_WIN32)
    return mosaic::install::windows::localAppDataDirectory() / "Mosaic";
#else
    if (auto data = environment("XDG_DATA_HOME")) return fromUtf8(*data) / "mosaic";
    if (auto home = environment("HOME")) return fromUtf8(*home) / ".local" / "share" / "mosaic";
    return fs::current_path() / ".mosaic";
#endif
}

fs::path runnerConfigPath(const ApplicationLibrary& library) { return library.root() / "runner.path"; }

/// Runner resolution order: $MOSAIC_RUN, <library>/runner.path, then a
/// mosaic-run beside this tool (installed layout) or in the sibling build
/// directory (build-tree layout).
std::optional<fs::path> resolveRunner(const ApplicationLibrary& library, const fs::path& self) {
#if defined(_WIN32)
    const fs::path name = "mosaic-run.exe";
#else
    const fs::path name = "mosaic-run";
#endif
    std::error_code error;
    if (auto configured = environment("MOSAIC_RUN"); configured && fs::is_regular_file(fromUtf8(*configured), error))
        return fromUtf8(*configured);
    if (std::ifstream stream(runnerConfigPath(library), std::ios::binary); stream) {
        std::string line;
        std::getline(stream, line);
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (!line.empty() && fs::is_regular_file(fromUtf8(line), error)) return fromUtf8(line);
    }
    for (const auto& candidate : {self.parent_path() / name,
                                  self.parent_path().parent_path() / "mosaic-run" / name}) {
        if (fs::is_regular_file(candidate, error)) return candidate;
    }
    return std::nullopt;
}

void printUsage(std::ostream& out) {
    out << "Usage: mosaic-install [--root DIR] [--quiet] [--desktop-shortcut] [--no-shell] <command>\n"
           "\n"
           "Commands:\n"
           "  <package> | --install <package>  Install a .xip, .dmg, .pkg or .app\n"
           "  --detect <package>               Print the recognised package format\n"
           "  --list                           List installed applications\n"
           "  --launch <bundle-id> [args...]   Start an installed application\n"
           "  --uninstall <bundle-id>          Remove an installed application\n"
           "  --set-runner <mosaic-run>        Pin the mosaic-run used by --launch\n"
#if defined(_WIN32)
           "  --register                       Associate .xip/.dmg/.pkg with Mosaic (per user)\n"
           "  --unregister                     Remove the Mosaic file associations\n"
#endif
           "\n"
           "The library defaults to $MOSAIC_HOME, else the per-user application data folder.\n";
}

struct Options {
    fs::path root;
    bool quiet = false;
    bool desktopShortcut = false;
    bool shellIntegration = true;  ///< Start menu + uninstall entry on Windows.
    bool interactive = false;  ///< Started by a double click: report through dialogs.
};

void report(const Options& options, const std::string& title, const std::string& message, bool error) {
    (error ? std::cerr : std::cout) << (error ? "mosaic-install: " : "") << message << "\n";
#if defined(_WIN32)
    if (options.interactive && error)
        mosaic::install::windows::showError(mosaic::install::windows::widen(title),
                                            mosaic::install::windows::widen(message));
#else
    (void)options;
    (void)title;
#endif
}

int launch(const Options& options, const ApplicationLibrary& library, const fs::path& self,
           const std::string& bundleId, const std::vector<std::string>& extra) {
    InstallReceipt receipt;
    if (auto status = library.find(bundleId, receipt); !status) {
        report(options, "Mosaic", status.message, true);
        return 1;
    }
    const auto runner = resolveRunner(library, self);
    if (!runner) {
        report(options, receipt.displayName,
               "mosaic-run was not found. Place it beside mosaic-install, set MOSAIC_RUN, or run "
               "mosaic-install --set-runner <path>.",
               true);
        return 1;
    }
#if defined(_WIN32)
    std::vector<std::wstring> arguments{L"--execute", receipt.bundlePath.wstring()};
    for (const auto& argument : extra) arguments.push_back(mosaic::install::windows::widen(argument));
    int exitCode = 1;
    if (auto status = mosaic::install::windows::runProcess(*runner, arguments,
                                                           receipt.bundlePath.parent_path(), exitCode);
        !status) {
        report(options, receipt.displayName, status.message, true);
        return 1;
    }
    if (exitCode != 0 && options.interactive)
        report(options, receipt.displayName,
               receipt.displayName + " exited with code " + std::to_string(exitCode) +
                   ". See the console output for the Mosaic runtime log.",
               true);
    return exitCode;
#else
    std::string command = "\"" + toUtf8(*runner) + "\" --execute \"" + toUtf8(receipt.bundlePath) + "\"";
    for (const auto& argument : extra) command += " \"" + argument + "\"";
    return std::system(command.c_str());
#endif
}

int install(const Options& options, const ApplicationLibrary& library, const fs::path& self,
            const std::string& package) {
    const auto source = fromUtf8(package);
    mosaic::installer::PackageFormat format{};
    if (auto status = mosaic::installer::detectPackageFormat(source, format); !status) {
        report(options, "Mosaic", status.message, true);
        return 1;
    }
    if (!options.quiet)
        std::cout << "Installing " << toUtf8(source.filename()) << " ("
                  << mosaic::installer::packageFormatName(format) << ") into "
                  << toUtf8(library.root()) << "\n";

    mosaic::installer::InstallOptions installOptions;
    int lastPercent = -1;
    std::string lastPhase;
    installOptions.progress = [&](std::string_view phase, std::uint64_t done, std::uint64_t total) {
        if (options.quiet || total == 0) return;
        const int percent = static_cast<int>(done * 100 / total);
        if (percent == lastPercent && phase == lastPhase) return;
        lastPercent = percent;
        lastPhase = std::string(phase);
        std::cout << "\r  " << phase << ": " << percent << "%   " << std::flush;
        if (percent == 100) std::cout << "\n";
    };

    std::vector<InstallReceipt> installed;
    if (auto status = library.install(source, installOptions, installed); !status) {
        if (!options.quiet) std::cout << "\n";
        report(options, "Mosaic", "installation failed: " + status.message, true);
        return 1;
    }

    std::string summary;
    for (const auto& receipt : installed) {
#if defined(_WIN32)
        if (!options.shellIntegration) {
        } else if (auto status = mosaic::install::windows::registerApplication(
                receipt, self, library.root(), options.desktopShortcut);
            !status)
            report(options, receipt.displayName, "installed, but shell integration failed: " + status.message,
                   true);
#endif
        summary += receipt.displayName + (receipt.version.empty() ? "" : " " + receipt.version) + "\n";
        if (!options.quiet)
            std::cout << "Installed " << receipt.displayName << " " << receipt.version << " ("
                      << receipt.bundleIdentifier << ")\n  " << toUtf8(receipt.bundlePath) << "\n";
    }

#if defined(_WIN32)
    if (options.interactive && installed.size() == 1) {
        const auto& receipt = installed.front();
        const bool open = mosaic::install::windows::showInstallResult(
            mosaic::install::windows::widen("Mosaic"),
            mosaic::install::windows::widen(
                receipt.displayName + " has been installed.\n\nIt is now in the Start menu and in "
                "Settings > Apps > Installed apps.\n\nOpen it now?"),
            true);
        if (open) return launch(options, library, self, receipt.bundleIdentifier, {});
    } else if (options.interactive) {
        mosaic::install::windows::showInstallResult(
            mosaic::install::windows::widen("Mosaic"),
            mosaic::install::windows::widen("Installed:\n" + summary), false);
    }
#else
    (void)self;
#endif
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
#if defined(_WIN32)
    std::vector<std::string> args = mosaic::install::windows::commandLineArguments();
#else
    std::vector<std::string> args(argv, argv + argc);
#endif
    const fs::path self = executablePath(argc > 0 ? argv[0] : "mosaic-install");
    Options options;
#if defined(_WIN32)
    options.interactive = mosaic::install::windows::ownsConsoleWindow();
#endif

    std::size_t index = 1;
    for (; index < args.size(); ++index) {
        const std::string& option = args[index];
        if (option == "--root" && index + 1 < args.size()) {
            options.root = fromUtf8(args[++index]);
        } else if (option == "--quiet") {
            options.quiet = true;
            options.interactive = false;
        } else if (option == "--desktop-shortcut") {
            options.desktopShortcut = true;
        } else if (option == "--no-shell") {
            options.shellIntegration = false;
        } else {
            break;
        }
    }
    if (index >= args.size() || args[index] == "--help" || args[index] == "-h") {
        printUsage(index >= args.size() ? std::cerr : std::cout);
        return index >= args.size() ? 2 : 0;
    }
    if (options.root.empty()) options.root = defaultLibraryRoot();
    const ApplicationLibrary library(fs::absolute(options.root));

    const std::string command = args[index];
    const auto argument = [&](std::size_t offset) -> std::optional<std::string> {
        if (index + offset < args.size()) return args[index + offset];
        return std::nullopt;
    };

    if (command == "--install" || command.rfind("--", 0) != 0) {
        const auto package = command == "--install" ? argument(1) : std::optional<std::string>(command);
        if (!package) {
            printUsage(std::cerr);
            return 2;
        }
        return install(options, library, self, *package);
    }
    if (command == "--detect") {
        if (!argument(1)) return 2;
        mosaic::installer::PackageFormat format{};
        const auto status = mosaic::installer::detectPackageFormat(fromUtf8(*argument(1)), format);
        if (!status) {
            std::cerr << "mosaic-install: " << status.message << "\n";
            return 1;
        }
        std::cout << mosaic::installer::packageFormatName(format) << "\n";
        return 0;
    }
    if (command == "--list") {
        std::vector<InstallReceipt> receipts;
        if (auto status = library.list(receipts); !status) {
            std::cerr << "mosaic-install: " << status.message << "\n";
            return 1;
        }
        for (const auto& receipt : receipts)
            std::cout << receipt.bundleIdentifier << "\t" << receipt.displayName << "\t"
                      << receipt.version << "\t" << toUtf8(receipt.bundlePath) << "\n";
        return 0;
    }
    if (command == "--launch") {
        if (!argument(1)) return 2;
        std::vector<std::string> extra(args.begin() + static_cast<std::ptrdiff_t>(index + 2), args.end());
        return launch(options, library, self, *argument(1), extra);
    }
    if (command == "--uninstall") {
        if (!argument(1)) return 2;
        InstallReceipt removed;
        if (auto status = library.uninstall(*argument(1), removed); !status) {
            report(options, "Mosaic", "uninstall failed: " + status.message, true);
            return 1;
        }
#if defined(_WIN32)
        if (!options.shellIntegration) {
        } else if (auto status = mosaic::install::windows::unregisterApplication(removed); !status)
            report(options, removed.displayName, status.message, true);
        if (options.interactive)
            mosaic::install::windows::showInstallResult(
                mosaic::install::windows::widen("Mosaic"),
                mosaic::install::windows::widen(removed.displayName + " has been removed."), false);
#endif
        if (!options.quiet) std::cout << "Removed " << removed.displayName << "\n";
        return 0;
    }
    if (command == "--set-runner") {
        if (!argument(1)) return 2;
        const auto runner = fs::absolute(fromUtf8(*argument(1)));
        std::error_code error;
        if (!fs::is_regular_file(runner, error)) {
            std::cerr << "mosaic-install: runner does not exist: " << toUtf8(runner) << "\n";
            return 1;
        }
        fs::create_directories(library.root(), error);
        std::ofstream(runnerConfigPath(library), std::ios::binary | std::ios::trunc) << toUtf8(runner) << "\n";
        std::cout << "runner=" << toUtf8(runner) << "\n";
        return 0;
    }
#if defined(_WIN32)
    if (command == "--register" || command == "--unregister") {
        std::vector<std::string> lines;
        const auto status = command == "--register"
            ? mosaic::install::windows::registerFileAssociations(self, lines)
            : mosaic::install::windows::unregisterFileAssociations(lines);
        for (const auto& line : lines) std::cout << line << "\n";
        if (!status) {
            std::cerr << "mosaic-install: " << status.message << "\n";
            return 1;
        }
        return 0;
    }
#endif
    printUsage(std::cerr);
    return 2;
}
