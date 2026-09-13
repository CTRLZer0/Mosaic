#include <mosaic/process/GuestArtifact.h>

#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>

int main() {
    namespace fs = std::filesystem;
    using mosaic::process::GuestArtifactInfo;
    using mosaic::process::GuestArtifactKind;

    const fs::path root = fs::temp_directory_path() / "mosaic-guest-artifact-contract";
    fs::remove_all(root);
    fs::create_directories(root);

    const fs::path android = root / "Example.android";
    fs::create_directories(android);
    std::ofstream(android / "base.apk", std::ios::binary).put('x');
    GuestArtifactInfo info;
    auto status = mosaic::process::inspectGuestArtifact(android.string(), info);
    assert(status && info.kind == GuestArtifactKind::AndroidPackage);
    assert(fs::path(info.containerPath) == fs::weakly_canonical(android));
    assert(fs::path(info.launchPath) == fs::weakly_canonical(android / "base.apk"));

    const fs::path looseApk = root / "Loose.APK";
    std::ofstream(looseApk, std::ios::binary).put('x');
    status = mosaic::process::inspectGuestArtifact(looseApk.string(), info);
    assert(status && info.kind == GuestArtifactKind::AndroidPackage);
    assert(fs::path(info.launchPath) == fs::weakly_canonical(looseApk));

    const fs::path apple = root / "Example.app";
    fs::create_directories(apple / "Contents");
    std::ofstream(apple / "Contents" / "Info.plist").put('x');
    status = mosaic::process::inspectGuestArtifact(apple.string(), info);
    assert(status && info.kind == GuestArtifactKind::AppleApplicationBundle);

    status = mosaic::process::inspectGuestArtifact((root / "unknown.bin").string(), info);
    assert(!status);

    fs::remove_all(root);
    return 0;
}
