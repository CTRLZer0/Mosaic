#include <Legacy32GuestImageLocator.h>

#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using namespace mosaic::legacy32;

namespace {

struct TempTree {
    std::filesystem::path root;

    TempTree() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = std::filesystem::temp_directory_path() /
               ("mosaic-legacy32-locator-" + std::to_string(stamp));
        std::filesystem::create_directories(root);
    }

    ~TempTree() {
        std::error_code error;
        std::filesystem::remove_all(root, error);
    }

    static void touch(const std::filesystem::path& path) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        stream << "legacy32";
        assert(stream.good());
    }
};

} // namespace

int main() {
    TempTree tree;
    const auto bundle = tree.root / "VLC.app";
    const auto system = tree.root / "guest-root";
    const auto outside = tree.root / "outside.dylib";

    TempTree::touch(bundle / "VLC");
    TempTree::touch(bundle / "Frameworks" / "Guest.framework" / "Guest");
    TempTree::touch(system / "usr" / "lib" / "libc++.1.dylib");
    TempTree::touch(system / "System" / "Library" / "Frameworks" /
                    "UIKit.framework" / "UIKit");
    TempTree::touch(outside);

    Legacy32GuestImageLocatorConfig config;
    config.sourceBundlePath = bundle.string();
    config.guestBundlePath = "/Applications/VLC.app";
    config.guestSystemRoot = system.string();

    Dyld32ImageLocator locator;
    assert(makeLegacy32GuestImageLocator(config, locator));

    std::string resolved;
    assert(locator("/Applications/VLC.app/VLC", resolved));
    assert(std::filesystem::equivalent(resolved, bundle / "VLC"));

    assert(locator("/Applications/VLC.app/Frameworks/Guest.framework/Guest", resolved));
    assert(std::filesystem::equivalent(
        resolved, bundle / "Frameworks" / "Guest.framework" / "Guest"));

    assert(locator("/usr/lib/libc++.1.dylib", resolved));
    assert(std::filesystem::equivalent(resolved, system / "usr" / "lib" / "libc++.1.dylib"));

    assert(locator("/System/Library/Frameworks/UIKit.framework/UIKit", resolved));
    assert(std::filesystem::equivalent(
        resolved, system / "System" / "Library" / "Frameworks" /
                      "UIKit.framework" / "UIKit"));

    const auto outsideStatus = locator("/etc/passwd", resolved);
    assert(!outsideStatus);

    std::error_code symlinkError;
    std::filesystem::create_symlink(
        outside, system / "usr" / "lib" / "escape.dylib", symlinkError);
    if (!symlinkError) {
        const auto escapeStatus = locator("/usr/lib/escape.dylib", resolved);
        assert(!escapeStatus);
        assert(escapeStatus.code == mosaic::core::StatusCode::IntegrityFailure);
    }

    Legacy32GuestImageLocatorConfig invalid = config;
    invalid.guestBundlePath = "Applications/VLC.app";
    Dyld32ImageLocator rejected;
    assert(!makeLegacy32GuestImageLocator(invalid, rejected));

    Legacy32GuestImageLocatorConfig bundleOnly = config;
    bundleOnly.guestSystemRoot.clear();
    Dyld32ImageLocator bundleOnlyLocator;
    assert(makeLegacy32GuestImageLocator(bundleOnly, bundleOnlyLocator));
    assert(!bundleOnlyLocator("/usr/lib/libc++.1.dylib", resolved));
}
