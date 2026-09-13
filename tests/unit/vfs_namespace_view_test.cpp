#include <mosaic/vfs/NamespaceView.h>

#include <cassert>
#include <string>

using mosaic::vfs::NamespaceView;
using mosaic::vfs::NamespaceViewKind;

static void expectPath(const NamespaceView& view,
                       const char* canonical,
                       const char* guest) {
    const auto forward = view.guestPathForCanonical(canonical);
    assert(forward.has_value() && *forward == guest);
    const auto reverse = view.canonicalPathForGuest(guest);
    assert(reverse.has_value() && *reverse == canonical);
}

int main() {
    const auto mosaic = NamespaceView::create(NamespaceViewKind::Mosaic, "marco");
    expectPath(mosaic, "/Files/Projects/Mosaic", "/Files/Projects/Mosaic");
    expectPath(mosaic, "/AppData/demo", "/AppData/demo");

    const auto mac = NamespaceView::create(NamespaceViewKind::MacOS, "marco");
    expectPath(mac, "/Files/Projects/Mosaic", "/Users/marco/Documents/Projects/Mosaic");
    expectPath(mac, "/AppData/demo", "/Users/marco/Library/Containers/demo");
    expectPath(mac, "/Shared/team.txt", "/Users/Shared/team.txt");
    const auto ios = NamespaceView::create(NamespaceViewKind::IOS, "marco");
    expectPath(ios, "/Applications/App.app", "/var/containers/Bundle/Application/App.app");
    expectPath(ios, "/Files/report.txt", "/var/mobile/Documents/report.txt");
    expectPath(ios, "/AppData/demo", "/var/mobile/Containers/Data/Application/demo");

    const auto android = NamespaceView::create(NamespaceViewKind::Android, "marco");
    expectPath(android, "/Applications/com.example", "/data/app/com.example");
    expectPath(android, "/AppData/com.example", "/data/user/0/com.example");
    expectPath(android, "/Files/DCIM/photo.jpg", "/storage/emulated/0/DCIM/photo.jpg");
    expectPath(android, "/Shared/team.txt", "/mnt/mosaic/shared/team.txt");

    assert(!android.guestPathForCanonical("relative/path").has_value());
    assert(!android.canonicalPathForGuest("relative/path").has_value());
    assert(android.canonicalPathForGuest("/storage/emulated/0/../0/DCIM").value() ==
           "/Files/DCIM");
    return 0;
}
