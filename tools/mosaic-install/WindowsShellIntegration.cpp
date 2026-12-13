/*
 * Mosaic — Windows shell integration for installed guest applications.
 * Copyright (C) 2026 seregonwar and Mosaic contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#if defined(_WIN32)

#include "WindowsShellIntegration.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <array>
#include <chrono>
#include <ctime>

namespace mosaic::install::windows {
namespace {

namespace fs = std::filesystem;

constexpr wchar_t kProgId[] = L"Mosaic.ApplePackage";
constexpr wchar_t kClassesRoot[] = L"Software\\Classes\\";
constexpr wchar_t kUninstallRoot[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\";
constexpr std::array<const wchar_t*, 3> kExtensions{L".xip", L".dmg", L".pkg"};

core::Status failure(std::string message) {
    return core::Status::error(core::StatusCode::InternalError, message);
}

std::string lastErrorText(LSTATUS code) {
    wchar_t* buffer = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                       FORMAT_MESSAGE_IGNORE_INSERTS,
                   nullptr, static_cast<DWORD>(code), 0, reinterpret_cast<wchar_t*>(&buffer), 0,
                   nullptr);
    std::string text = buffer ? narrow(buffer) : "error " + std::to_string(code);
    if (buffer) LocalFree(buffer);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' '))
        text.pop_back();
    return text;
}

class RegistryKey {
public:
    RegistryKey() = default;
    ~RegistryKey() { if (key_) RegCloseKey(key_); }
    RegistryKey(const RegistryKey&) = delete;
    RegistryKey& operator=(const RegistryKey&) = delete;

    LSTATUS create(const std::wstring& path) {
        return RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0,
                               KEY_READ | KEY_WRITE, nullptr, &key_, nullptr);
    }
    LSTATUS setString(const wchar_t* name, const std::wstring& value) {
        return RegSetValueExW(key_, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                              static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    }
    LSTATUS setDword(const wchar_t* name, DWORD value) {
        return RegSetValueExW(key_, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value),
                              sizeof(value));
    }
    LSTATUS setEmpty(const wchar_t* name) {
        return RegSetValueExW(key_, name, 0, REG_NONE, nullptr, 0);
    }

private:
    HKEY key_ = nullptr;
};

/// Default value of a key in the merged HKCR view (machine + user).
std::wstring classesDefault(const std::wstring& subkey) {
    std::array<wchar_t, 512> buffer{};
    DWORD size = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CLASSES_ROOT, subkey.c_str(), nullptr, RRF_RT_REG_SZ, nullptr,
                     buffer.data(), &size) != ERROR_SUCCESS)
        return {};
    return buffer.data();
}

std::wstring userClassesDefault(const std::wstring& subkey) {
    std::array<wchar_t, 512> buffer{};
    DWORD size = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    const std::wstring path = std::wstring(kClassesRoot) + subkey;
    if (RegGetValueW(HKEY_CURRENT_USER, path.c_str(), nullptr, RRF_RT_REG_SZ, nullptr,
                     buffer.data(), &size) != ERROR_SUCCESS)
        return {};
    return buffer.data();
}

std::wstring quoted(const fs::path& path) { return L"\"" + path.wstring() + L"\""; }

std::wstring safeFileName(std::wstring name) {
    for (auto& c : name)
        if (c < 0x20 || wcschr(L"\\/:*?\"<>|", c)) c = L'_';
    while (!name.empty() && (name.back() == L'.' || name.back() == L' ')) name.pop_back();
    return name.empty() ? L"Application" : name;
}

fs::path knownFolder(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &raw))) return {};
    fs::path path(raw);
    CoTaskMemFree(raw);
    return path;
}

fs::path startMenuFolder() {
    const auto programs = knownFolder(FOLDERID_Programs);
    return programs.empty() ? fs::path{} : programs / L"Mosaic";
}

std::wstring uninstallKey(const installer::InstallReceipt& receipt) {
    return std::wstring(kUninstallRoot) + L"Mosaic." + widen(receipt.bundleIdentifier);
}

core::Status createShortcut(const fs::path& link, const fs::path& target, const std::wstring& args,
                            const fs::path& icon, const fs::path& workingDirectory,
                            const std::wstring& description) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninit = SUCCEEDED(init);
    IShellLinkW* shellLink = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&shellLink));
    if (SUCCEEDED(hr)) {
        shellLink->SetPath(target.c_str());
        shellLink->SetArguments(args.c_str());
        shellLink->SetWorkingDirectory(workingDirectory.c_str());
        shellLink->SetDescription(description.c_str());
        if (!icon.empty()) shellLink->SetIconLocation(icon.c_str(), 0);
        IPersistFile* file = nullptr;
        hr = shellLink->QueryInterface(IID_PPV_ARGS(&file));
        if (SUCCEEDED(hr)) {
            hr = file->Save(link.c_str(), TRUE);
            file->Release();
        }
        shellLink->Release();
    }
    if (uninit) CoUninitialize();
    if (FAILED(hr))
        return failure("cannot create shortcut " + narrow(link.wstring()) + " (HRESULT " +
                       std::to_string(static_cast<long>(hr)) + ")");
    return core::Status::ok();
}

std::wstring todayYmd() {
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
    localtime_s(&local, &now);
    std::array<wchar_t, 16> buffer{};
    wcsftime(buffer.data(), buffer.size(), L"%Y%m%d", &local);
    return buffer.data();
}

}  // namespace

std::wstring widen(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                                         nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), size);
    return out;
}

std::string narrow(std::wstring_view wide) {
    if (wide.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()),
                                         nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), size,
                        nullptr, nullptr);
    return out;
}

std::vector<std::string> commandLineArguments() {
    int count = 0;
    LPWSTR* raw = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::string> arguments;
    for (int i = 0; raw && i < count; ++i) arguments.push_back(narrow(raw[i]));
    if (raw) LocalFree(raw);
    return arguments;
}

fs::path currentExecutable() {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) return {};
        if (length < buffer.size()) {
            buffer.resize(length);
            return fs::path(buffer);
        }
        buffer.resize(buffer.size() * 2);
    }
}

fs::path localAppDataDirectory() { return knownFolder(FOLDERID_LocalAppData); }

core::Status registerApplication(const installer::InstallReceipt& receipt,
                                 const fs::path& installerExe, const fs::path& libraryRoot,
                                 bool desktopShortcut) {
    const auto name = widen(receipt.displayName);
    const auto launchArgs = L"--root " + quoted(libraryRoot) + L" --launch " +
                            widen(receipt.bundleIdentifier);
    const auto icon = receipt.iconPath.empty() ? installerExe : receipt.iconPath;
    const auto description = name + L" (macOS app via Mosaic)";

    const auto menu = startMenuFolder();
    if (menu.empty()) return failure("cannot resolve the Start menu folder");
    std::error_code error;
    fs::create_directories(menu, error);
    auto status = createShortcut(menu / (safeFileName(name) + L".lnk"), installerExe, launchArgs,
                                 icon, receipt.bundlePath.parent_path(), description);
    if (!status) return status;
    if (desktopShortcut) {
        const auto desktop = knownFolder(FOLDERID_Desktop);
        if (!desktop.empty()) {
            status = createShortcut(desktop / (safeFileName(name) + L".lnk"), installerExe,
                                    launchArgs, icon, receipt.bundlePath.parent_path(), description);
            if (!status) return status;
        }
    }

    RegistryKey key;
    LSTATUS rc = key.create(uninstallKey(receipt));
    if (rc != ERROR_SUCCESS) return failure("cannot create uninstall entry: " + lastErrorText(rc));
    key.setString(L"DisplayName", name);
    key.setString(L"DisplayVersion", widen(receipt.version));
    key.setString(L"Publisher", L"Mosaic (" + widen(receipt.bundleIdentifier) + L")");
    key.setString(L"DisplayIcon", icon.wstring());
    key.setString(L"InstallLocation", receipt.bundlePath.wstring());
    key.setString(L"InstallDate", todayYmd());
    key.setString(L"Comments", L"macOS application installed by Mosaic");
    key.setString(L"UninstallString", quoted(installerExe) + L" --root " + quoted(libraryRoot) +
                                          L" --uninstall " + widen(receipt.bundleIdentifier));
    key.setString(L"QuietUninstallString", quoted(installerExe) + L" --root " +
                                               quoted(libraryRoot) + L" --quiet --uninstall " +
                                               widen(receipt.bundleIdentifier));
    key.setDword(L"NoModify", 1);
    key.setDword(L"NoRepair", 1);
    key.setDword(L"EstimatedSize", static_cast<DWORD>(std::min<std::uint64_t>(
                                       receipt.installedBytes / 1024, 0xffffffffull)));
    return core::Status::ok();
}

core::Status unregisterApplication(const installer::InstallReceipt& receipt) {
    const auto name = safeFileName(widen(receipt.displayName)) + L".lnk";
    std::error_code error;
    if (const auto menu = startMenuFolder(); !menu.empty()) {
        fs::remove(menu / name, error);
        if (fs::is_empty(menu, error)) fs::remove(menu, error);
    }
    if (const auto desktop = knownFolder(FOLDERID_Desktop); !desktop.empty())
        fs::remove(desktop / name, error);
    const LSTATUS rc = RegDeleteTreeW(HKEY_CURRENT_USER, uninstallKey(receipt).c_str());
    if (rc != ERROR_SUCCESS && rc != ERROR_FILE_NOT_FOUND)
        return failure("cannot remove uninstall entry: " + lastErrorText(rc));
    return core::Status::ok();
}

core::Status registerFileAssociations(const fs::path& installerExe, std::vector<std::string>& report) {
    const std::wstring progRoot = std::wstring(kClassesRoot) + kProgId;
    const std::wstring command = quoted(installerExe) + L" --install \"%1\"";
    {
        RegistryKey key;
        LSTATUS rc = key.create(progRoot);
        if (rc != ERROR_SUCCESS) return failure("cannot create ProgID: " + lastErrorText(rc));
        key.setString(nullptr, L"Apple application package");
        key.setString(L"FriendlyTypeName", L"Apple application package (Mosaic)");
    }
    {
        RegistryKey key;
        key.create(progRoot + L"\\DefaultIcon");
        key.setString(nullptr, quoted(installerExe) + L",0");
    }
    for (const auto* verb : {L"\\shell\\open", L"\\shell\\MosaicInstall"}) {
        RegistryKey key;
        key.create(progRoot + verb);
        key.setString(nullptr, L"Install with Mosaic");
        key.setString(L"Icon", quoted(installerExe));
        RegistryKey commandKey;
        LSTATUS rc = commandKey.create(progRoot + verb + L"\\command");
        if (rc != ERROR_SUCCESS) return failure("cannot create shell verb: " + lastErrorText(rc));
        commandKey.setString(nullptr, command);
    }
    {
        RegistryKey key;
        key.create(std::wstring(kClassesRoot) + L"Applications\\" + installerExe.filename().wstring() +
                   L"\\shell\\open\\command");
        key.setString(nullptr, command);
    }

    for (const auto* extension : kExtensions) {
        const std::wstring extensionKey = std::wstring(kClassesRoot) + extension;
        {
            RegistryKey key;
            LSTATUS rc = key.create(extensionKey + L"\\OpenWithProgids");
            if (rc != ERROR_SUCCESS)
                return failure("cannot register " + narrow(extension) + ": " + lastErrorText(rc));
            key.setEmpty(kProgId);
        }
        // Take the default only when nothing else (machine or user) owns the
        // extension, or when it already points at us. Never hijack an existing
        // association; the context-menu verb below still offers Mosaic.
        const auto existing = classesDefault(extension);
        if (existing.empty() || existing == kProgId || userClassesDefault(extension) == kProgId) {
            RegistryKey key;
            key.create(extensionKey);
            key.setString(nullptr, kProgId);
            report.push_back(narrow(extension) + ": double click installs with Mosaic");
        } else {
            report.push_back(narrow(extension) + ": kept existing default '" + narrow(existing) +
                             "', Mosaic added to Open with / context menu");
            if (const auto* name = existing.c_str(); *name) {
                RegistryKey key;
                key.create(std::wstring(kClassesRoot) + L"SystemFileAssociations\\" + extension +
                           L"\\shell\\MosaicInstall");
                key.setString(nullptr, L"Install with Mosaic");
                key.setString(L"Icon", quoted(installerExe));
                RegistryKey commandKey;
                commandKey.create(std::wstring(kClassesRoot) + L"SystemFileAssociations\\" +
                                  extension + L"\\shell\\MosaicInstall\\command");
                commandKey.setString(nullptr, command);
            }
        }
    }

    // Unpacked bundles arrive as folders named *.app: offer the verb on them.
    {
        RegistryKey key;
        key.create(std::wstring(kClassesRoot) + L"Directory\\shell\\MosaicInstall");
        key.setString(nullptr, L"Install with Mosaic");
        key.setString(L"Icon", quoted(installerExe));
        key.setString(L"AppliesTo", L"System.ItemNameDisplay:~>\".app\"");
        RegistryKey commandKey;
        commandKey.create(std::wstring(kClassesRoot) + L"Directory\\shell\\MosaicInstall\\command");
        commandKey.setString(nullptr, command);
        report.push_back("*.app folders: 'Install with Mosaic' in the context menu");
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return core::Status::ok();
}

core::Status unregisterFileAssociations(std::vector<std::string>& report) {
    auto removeTree = [](const std::wstring& path) {
        RegDeleteTreeW(HKEY_CURRENT_USER, path.c_str());
    };
    for (const auto* extension : kExtensions) {
        const std::wstring extensionKey = std::wstring(kClassesRoot) + extension;
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, (extensionKey + L"\\OpenWithProgids").c_str(), 0,
                          KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
            RegDeleteValueW(key, kProgId);
            RegCloseKey(key);
        }
        if (userClassesDefault(extension) == kProgId &&
            RegOpenKeyExW(HKEY_CURRENT_USER, extensionKey.c_str(), 0, KEY_SET_VALUE, &key) ==
                ERROR_SUCCESS) {
            RegDeleteValueW(key, nullptr);
            RegCloseKey(key);
        }
        removeTree(std::wstring(kClassesRoot) + L"SystemFileAssociations\\" + extension +
                   L"\\shell\\MosaicInstall");
        report.push_back(narrow(extension) + ": Mosaic association removed");
    }
    removeTree(std::wstring(kClassesRoot) + kProgId);
    removeTree(std::wstring(kClassesRoot) + L"Directory\\shell\\MosaicInstall");
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return core::Status::ok();
}

bool ownsConsoleWindow() {
    DWORD processes[2] = {};
    return GetConsoleProcessList(processes, 2) == 1;
}

bool showInstallResult(const std::wstring& title, const std::wstring& message, bool offerOpen) {
    const UINT flags = (offerOpen ? MB_YESNO : MB_OK) | MB_ICONINFORMATION | MB_SETFOREGROUND;
    return MessageBoxW(GetConsoleWindow(), message.c_str(), title.c_str(), flags) == IDYES;
}

void showError(const std::wstring& title, const std::wstring& message) {
    MessageBoxW(GetConsoleWindow(), message.c_str(), title.c_str(),
                MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
}

core::Status runProcess(const fs::path& runner, const std::vector<std::wstring>& arguments,
                        const fs::path& workingDirectory, int& exitCode) {
    auto quote = [](const std::wstring& value) {
        if (!value.empty() && value.find_first_of(L" \t\"") == std::wstring::npos) return value;
        std::wstring out = L"\"";
        std::size_t backslashes = 0;
        for (const wchar_t c : value) {
            if (c == L'\\') { ++backslashes; continue; }
            if (c == L'"') out.append(backslashes * 2 + 1, L'\\');
            else out.append(backslashes, L'\\');
            backslashes = 0;
            out.push_back(c);
        }
        out.append(backslashes * 2, L'\\');
        out.push_back(L'"');
        return out;
    };
    std::wstring commandLine = quote(runner.wstring());
    for (const auto& argument : arguments) commandLine += L" " + quote(argument);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(runner.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        workingDirectory.empty() ? nullptr : workingDirectory.c_str(), &startup,
                        &process))
        return failure("cannot start " + narrow(runner.wstring()) + ": " +
                       lastErrorText(static_cast<LSTATUS>(GetLastError())));
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    exitCode = static_cast<int>(code);
    return core::Status::ok();
}

}  // namespace mosaic::install::windows

#endif
