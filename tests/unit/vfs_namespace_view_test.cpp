#include <mosaic/vfs/NamespaceView.h>
#include "TestSupport.h"

int main() {
    using namespace mosaic::vfs;
    const auto mosaic = NamespaceView::create(NamespaceViewKind::Mosaic, "marco");
    const auto mac = NamespaceView::create(NamespaceViewKind::MacOS, "marco");
    const auto ios = NamespaceView::create(NamespaceViewKind::IOS, "marco");
    const auto android = NamespaceView::create(NamespaceViewKind::Android, "marco");

    require(mosaic.guestPathForCanonical("/Files/Projects/Mosaic") == "/Files/Projects/Mosaic",
            "Mosaic view preserves canonical Files paths");
    require(mac.guestPathForCanonical("/Files/Projects/Mosaic") ==
                "/Users/marco/Documents/Projects/Mosaic",
            "macOS view projects canonical Files into Documents");
    require(ios.guestPathForCanonical("/Files/Projects/Mosaic") ==
                "/var/mobile/Documents/Projects/Mosaic",
            "iOS view projects canonical Files into mobile Documents");
    require(android.guestPathForCanonical("/Files/Projects/Mosaic") ==
                "/storage/emulated/0/Projects/Mosaic",
            "Android view projects canonical Files into primary shared storage");
    require(android.canonicalPathForGuest("/storage/emulated/0/Projects/Mosaic") ==
                "/Files/Projects/Mosaic",
            "Android view translates back to the same canonical object");
    require(mac.canonicalPathForGuest("/Users/marco/Library/Containers/com.example/data") ==
                "/AppData/com.example/data",
            "macOS container view maps back to canonical AppData");
    require(android.guestPathForCanonical("/Applications/com.example/base.apk") ==
                "/data/app/com.example/base.apk",
            "Android application view projects the shared Applications tree");
    require(mac.canonicalPathForGuest("/Users/marco/Documents/Projects/Mosaic") ==
                "/Files/Projects/Mosaic",
            "macOS namespace round-trips canonical Files paths");
    require(ios.canonicalPathForGuest("/var/mobile/Documents/report.txt") ==
                "/Files/report.txt",
            "iOS namespace round-trips canonical Files paths");
    require(android.canonicalPathForGuest("/mnt/mosaic/shared/team.txt") ==
                "/Shared/team.txt",
            "Android namespace round-trips canonical Shared paths");
    require(!android.guestPathForCanonical("relative/path").has_value() &&
                !android.canonicalPathForGuest("relative/path").has_value(),
            "namespace views reject non-absolute paths in both directions");
    require(android.canonicalPathForGuest("/storage/emulated/0/../0/DCIM") ==
                "/Files/DCIM",
            "namespace views normalize guest paths before reverse translation");
    return 0;
}
