/*
 * Mosaic — Apple application bundle layout contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies normalized macOS and iOS/iPadOS .app bundle inspection.
 */
#include <mosaic/process/ApplicationBundle.h>

#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace {

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    assert(stream.good());
    stream << text;
    assert(stream.good());
}

std::string plist(const std::string& identifier,
                  const std::string& executable,
                  const std::string& minimumSystemVersion = {},
                  const std::string& mainStoryboard = {}) {
    std::string minimum;
    if (!minimumSystemVersion.empty()) {
        minimum = "<key>MinimumOSVersion</key><string>" + minimumSystemVersion + "</string>\n";
    }
    std::string storyboard;
    if (!mainStoryboard.empty()) {
        storyboard = "<key>UIMainStoryboardFile</key><string>" + mainStoryboard + "</string>\n";
    }
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
           "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
           "<plist version=\"1.0\"><dict>\n"
           "<key>CFBundleIdentifier</key><string>" + identifier + "</string>\n"
           "<key>CFBundleExecutable</key><string>" + executable + "</string>\n"
           "<key>CFBundleDisplayName</key><string>Mosaic Test</string>\n"
           "<key>CFBundleShortVersionString</key><string>1.0</string>\n" +
           minimum + storyboard +
           "</dict></plist>\n";
}

}  // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() /
        ("mosaic-application-bundle-layout-" + std::to_string(::getpid()));
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);

    const auto mobile = root / "Mobile.app";
    writeText(mobile / "Info.plist", plist("dev.mosaic.test.mobile", "MobileGuest", "17.4", "Main"));
    writeText(mobile / "MobileGuest", "native-mobile-placeholder");

    mosaic::process::ApplicationInfo mobileInfo;
    auto status = mosaic::process::ApplicationBundle().inspect(mobile.string(), mobileInfo);
    assert(status);
    assert(mobileInfo.layout == mosaic::process::ApplicationBundleLayout::AppleMobileRoot);
    assert(mobileInfo.isNativeMobileApplication());
    assert(mobileInfo.minimumSystemVersion == "17.4");
    assert(mobileInfo.mainStoryboardName == "Main");
    assert(std::filesystem::path(mobileInfo.executablePath).filename() == "MobileGuest");
    assert(std::filesystem::path(mobileInfo.infoPlistPath).parent_path().filename() == "Mobile.app");

    const auto mac = root / "Desktop.app";
    writeText(mac / "Contents" / "Info.plist", plist("dev.mosaic.test.desktop", "DesktopGuest"));
    writeText(mac / "Contents" / "MacOS" / "DesktopGuest", "macos-placeholder");

    mosaic::process::ApplicationInfo macInfo;
    status = mosaic::process::ApplicationBundle().inspect(mac.string(), macInfo);
    assert(status);
    assert(macInfo.layout == mosaic::process::ApplicationBundleLayout::MacOSContents);
    assert(!macInfo.isNativeMobileApplication());
    assert(macInfo.minimumSystemVersion.empty());
    assert(macInfo.mainStoryboardName.empty());
    assert(std::filesystem::path(macInfo.executablePath).parent_path().filename() == "MacOS");

    const auto invalid = root / "Invalid.app";
    writeText(invalid / "Info.plist", plist("dev.mosaic.test.invalid", "../escape"));
    writeText(root / "escape", "outside");
    mosaic::process::ApplicationInfo invalidInfo;
    status = mosaic::process::ApplicationBundle().inspect(invalid.string(), invalidInfo);
    assert(!status);

    std::filesystem::remove_all(root);
    return 0;
}
