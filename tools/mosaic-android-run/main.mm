#import <AppKit/AppKit.h>

#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

#include <mosaic/android/AndroidRuntimeSession.h>
#include <mosaic/process/ProcessTransport.h>

namespace fs = std::filesystem;

@interface MosaicAndroidRunDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(nonatomic, strong) NSWindow* window;
@property(nonatomic, copy) NSString* packageName;
@property(nonatomic, copy) NSString* contentText;
@end

@implementation MosaicAndroidRunDelegate
- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    const NSRect frame = NSMakeRect(0, 0, 640, 420);
    self.window = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.title = self.packageName.length > 0
        ? [NSString stringWithFormat:@"Android — %@", self.packageName]
        : @"Android — Mosaic";
    self.window.delegate = self;

    NSTextField* label = [NSTextField labelWithString:(self.contentText != nil ? self.contentText : @"")];
    label.alignment = NSTextAlignmentCenter;
    label.font = [NSFont systemFontOfSize:28 weight:NSFontWeightSemibold];
    label.maximumNumberOfLines = 0;
    label.translatesAutoresizingMaskIntoConstraints = NO;
    [self.window.contentView addSubview:label];
    [NSLayoutConstraint activateConstraints:@[
        [label.centerXAnchor constraintEqualToAnchor:self.window.contentView.centerXAnchor],
        [label.centerYAnchor constraintEqualToAnchor:self.window.contentView.centerYAnchor],
        [label.leadingAnchor constraintGreaterThanOrEqualToAnchor:self.window.contentView.leadingAnchor constant:32],
        [label.trailingAnchor constraintLessThanOrEqualToAnchor:self.window.contentView.trailingAnchor constant:-32],
    ]];

    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
    (void)sender;
    return YES;
}
@end

static fs::path defaultVFSRoot() {
    NSArray<NSString*>* paths = NSSearchPathForDirectoriesInDomains(
        NSApplicationSupportDirectory, NSUserDomainMask, YES);
    NSString* base = paths.firstObject != nil ? paths.firstObject : NSTemporaryDirectory();
    return fs::path(base.fileSystemRepresentation) / "Mosaic" / "VFS";
}

static bool ensureVFSLayout(const fs::path& root, std::string& error) {
    std::error_code ec;
    for (const char* name : {"Applications", "AppData", "Files", "Shared"}) {
        fs::create_directories(root / name, ec);
        if (ec) {
            error = "cannot create Mosaic VFS directory '" +
                    (root / name).string() + "': " + ec.message();
            return false;
        }
    }
    return true;
}

static void drainTransport(const std::shared_ptr<mosaic::process::ProcessTransport>& transport) {
    if (!transport) return;
    for (const auto& chunk : transport->takeOutput(1024 * 1024)) {
        std::ostream& stream = chunk.stream == mosaic::process::ProcessStream::Stderr
            ? std::cerr : std::cout;
        stream << chunk.data;
    }
}

static int runAndroidPackage(const fs::path& sourceApk, const fs::path& vfsRoot) {
    mosaic::android::AndroidPreparedPackage prepared;
    auto status = mosaic::android::prepareAndroidRuntimePackage(sourceApk, prepared);
    if (!status) {
        std::cerr << "mosaic-android-run: APK preflight failed: " << status.message << '\n';
        return 1;
    }

    std::string layoutError;
    if (!ensureVFSLayout(vfsRoot, layoutError)) {
        std::cerr << "mosaic-android-run: " << layoutError << '\n';
        return 1;
    }

    const fs::path packageRoot = vfsRoot / "Applications" / prepared.launch.packageName;
    std::error_code ec;
    fs::create_directories(packageRoot, ec);
    if (ec) {
        std::cerr << "mosaic-android-run: cannot create package directory: " << ec.message() << '\n';
        return 1;
    }
    const fs::path installedApk = packageRoot / "base.apk";
    fs::copy_file(sourceApk, installedApk, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        std::cerr << "mosaic-android-run: APK install failed: " << ec.message() << '\n';
        return 1;
    }

    status = mosaic::android::prepareAndroidRuntimePackage(installedApk, prepared);
    if (!status) {
        std::cerr << "mosaic-android-run: installed APK validation failed: " << status.message << '\n';
        return 1;
    }
    auto transport = std::make_shared<mosaic::process::ProcessTransport>();
    mosaic::android::AndroidRuntimeSessionConfig config;
    config.inputKey = "macos-android-" + prepared.launch.packageName;
    config.screenWidth = 640;
    config.screenHeight = 420;
    config.launcherFrame = {0.0, 0.0, 640.0, 420.0};
    config.backend.sharedVfsRoot = vfsRoot.string();
    config.backend.sharedStorageAccess = mosaic::android::AndroidSharedStorageAccess::ReadWrite;
    config.backend.appKey = prepared.launch.packageName;
    config.backend.packageName = prepared.launch.packageName;
    config.backend.packageRoot = packageRoot.string();
    config.backend.transport = transport;
    config.backend.surfaceSlotRoot = (vfsRoot / ".runtime" / "android-surfaces").string();

    mosaic::android::AndroidRuntimeSession session;
    status = mosaic::android::AndroidRuntimeSession::create(std::move(prepared),
                                                             std::move(config), session);
    if (!status) {
        std::cerr << "mosaic-android-run: session creation failed: " << status.message << '\n';
        return 1;
    }
    status = session.launch();
    drainTransport(transport);
    if (!status) {
        std::cerr << "mosaic-android-run: launch failed: " << status.message << '\n';
        return 1;
    }

    const std::string packageName = session.package().launch.packageName;
    std::string content = session.execution() != nullptr
        ? std::string(session.execution()->contentViewText()) : std::string{};
    if (content.empty()) content = "Android Activity avviata da Mosaic";

    std::cout << "Android package: " << packageName << '\n'
              << "Installed APK:   " << installedApk << '\n'
              << "Mosaic VFS:      " << vfsRoot << '\n'
              << "Content view:    " << content << '\n';

    NSApplication* app = [NSApplication sharedApplication];
    app.activationPolicy = NSApplicationActivationPolicyRegular;
    MosaicAndroidRunDelegate* delegate = [MosaicAndroidRunDelegate new];
    delegate.packageName = [NSString stringWithUTF8String:packageName.c_str()];
    delegate.contentText = [NSString stringWithUTF8String:content.c_str()];
    app.delegate = delegate;
    [app run];

    status = session.terminate();
    drainTransport(transport);
    if (!status) {
        std::cerr << "mosaic-android-run: shutdown failed: " << status.message << '\n';
        return 1;
    }
    return 0;
}

static void printUsage() {
    std::cerr << "Usage: mosaic-android-run [--vfs-root DIR] <application.apk>\n";
}

int main(int argc, char** argv) {
    @autoreleasepool {
        fs::path vfsRoot = defaultVFSRoot();
        int index = 1;
        if (index < argc && std::string_view(argv[index]) == "--vfs-root") {
            if (++index >= argc) {
                printUsage();
                return 64;
            }
            vfsRoot = fs::absolute(argv[index++]);
        }
        if (index + 1 != argc) {
            printUsage();
            return 64;
        }
        const fs::path apk = fs::absolute(argv[index]);
        if (!fs::is_regular_file(apk)) {
            std::cerr << "mosaic-android-run: APK not found: " << apk << '\n';
            return 66;
        }
        return runAndroidPackage(apk, fs::absolute(vfsRoot));
    }
}
