/*
 * Mosaic — Windows shell integration for installed guest applications.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Per-user only (HKCU, the user's Start menu): installing a foreign app never
 * requires elevation, exactly like a per-user native Windows installer.
 */
#pragma once

#if defined(_WIN32)

#include <filesystem>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/installer/ApplicationInstaller.h>

namespace mosaic::install::windows {

std::wstring widen(std::string_view utf8);
std::string narrow(std::wstring_view wide);

/// UTF-8 arguments recovered from the UTF-16 command line.
std::vector<std::string> commandLineArguments();

std::filesystem::path currentExecutable();
std::filesystem::path localAppDataDirectory();

/// Start menu shortcut + Apps & Features ("Installed apps") entry.
core::Status registerApplication(const installer::InstallReceipt& receipt,
                                 const std::filesystem::path& installerExe,
                                 const std::filesystem::path& libraryRoot,
                                 bool desktopShortcut);
core::Status unregisterApplication(const installer::InstallReceipt& receipt);

/// Associates .xip/.dmg/.pkg with "Install with Mosaic" for the current user.
/// Existing default handlers of .dmg/.pkg are preserved: Mosaic is then only
/// offered through "Open with" and the context menu.
core::Status registerFileAssociations(const std::filesystem::path& installerExe,
                                      std::vector<std::string>& report);
core::Status unregisterFileAssociations(std::vector<std::string>& report);

/// True when the process owns its console, i.e. it was started from Explorer
/// (double click) rather than from an existing terminal.
bool ownsConsoleWindow();
/// Modal result dialog for double-click installs; returns true for "Open".
bool showInstallResult(const std::wstring& title, const std::wstring& message, bool offerOpen);
void showError(const std::wstring& title, const std::wstring& message);

/// Runs `runner` with arguments and waits; returns the child exit code.
core::Status runProcess(const std::filesystem::path& runner,
                        const std::vector<std::wstring>& arguments,
                        const std::filesystem::path& workingDirectory,
                        int& exitCode);

}  // namespace mosaic::install::windows

#endif
