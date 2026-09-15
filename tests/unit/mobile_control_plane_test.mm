#import <Foundation/Foundation.h>
#import "MosaicControlPlaneIO.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "mobile-control-plane test failed: " << message << '\n';
        std::abort();
    }
}

std::string readAll(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(stream),
                       std::istreambuf_iterator<char>());
}
}  // namespace

int main() {
    @autoreleasepool {
        require(MOSAICControlTokenIsSafe(@"550e8400-e29b-41d4-a716-446655440000"),
                "UUID-like control token is accepted");
        require(!MOSAICControlTokenIsSafe(@"../escaped") &&
                    !MOSAICControlTokenIsSafe(@"nested/token") &&
                    !MOSAICControlTokenIsSafe(@"møsaic"),
                "control tokens reject traversal and non-ASCII ambiguity");

        const fs::path root = fs::temp_directory_path() /
            ("mosaic-mobile-control-plane-" + std::to_string(getpid()));
        const fs::path outside = root.string() + "-outside";
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::remove_all(outside, ec);
        fs::create_directories(root, ec);
        fs::create_directories(outside, ec);
        require(!ec, "create control-plane fixtures");
        NSURL* directory = [NSURL fileURLWithPath:
            [NSString stringWithUTF8String:root.c_str()] isDirectory:YES];

        NSDictionary* payload = @{ @"schema": @1, @"nonce": @"safe-token" };
        require(MOSAICWriteControlPlist(directory, @"safe.request.plist", payload, 4096),
                "secure plist writer publishes direct child");
        NSDictionary* loaded = MOSAICReadControlPlist(directory, @"safe.request.plist", 4096);
        require([loaded[@"nonce"] isEqualToString:@"safe-token"],
                "secure plist reader round-trips payload");

        const fs::path victim = outside / "victim.plist";
        { std::ofstream stream(victim); stream << "victim-must-survive"; }
        fs::create_symlink(victim, root / "linked.request.plist", ec);
        require(!ec, "plant control request symlink");
        require(MOSAICReadControlPlist(directory, @"linked.request.plist", 4096) == nil,
                "secure plist reader refuses symlink request");
        require(readAll(victim) == "victim-must-survive",
                "symlink rejection leaves external request target unchanged");

        { std::ofstream stream(root / "oversized.request.plist", std::ios::binary);
          stream << std::string(8192, 'A'); }
        require(MOSAICReadControlPlist(directory, @"oversized.request.plist", 1024) == nil,
                "secure plist reader enforces pre-parse size limit");
        require(!MOSAICWriteControlPlist(directory, @"../escaped.response.plist", payload, 4096),
                "secure writer rejects traversal filename");
        require(!fs::exists(root.parent_path() / "escaped.response.plist"),
                "traversal rejection creates no escaped response");

        NSData* permissionBody = [@"version=1\nrequest_id=safe\ndecision=allow\n"
            dataUsingEncoding:NSUTF8StringEncoding];
        require(MOSAICWriteControlData(directory, @"permission.safe.response", permissionBody, 2048),
                "secure data writer publishes bounded permission response");
        NSData* permissionLoaded = MOSAICReadControlData(directory, @"permission.safe.response", 2048);
        require([permissionLoaded isEqualToData:permissionBody],
                "secure data reader round-trips permission response");
        const fs::path textVictim = outside / "permission-victim";
        { std::ofstream stream(textVictim); stream << "outside-permission"; }
        fs::create_symlink(textVictim, root / "permission.linked.request", ec);
        require(!ec, "plant permission request symlink");
        require(MOSAICReadControlData(directory, @"permission.linked.request", 20000) == nil,
                "secure data reader rejects permission request symlink");
        require(readAll(textVictim) == "outside-permission",
                "permission symlink rejection leaves external target untouched");

        const fs::path responseVictim = outside / "response-victim";
        { std::ofstream stream(responseVictim); stream << "response-victim"; }
        fs::create_symlink(responseVictim, root / "safe.response.plist", ec);
        require(!ec, "plant response destination symlink");
        require(MOSAICWriteControlPlist(directory, @"safe.response.plist", payload, 4096),
                "secure writer atomically replaces hostile destination entry");
        require(readAll(responseVictim) == "response-victim",
                "response publication never follows destination symlink");
        struct stat responseStat = {};
        require(lstat((root / "safe.response.plist").c_str(), &responseStat) == 0 &&
                    S_ISREG(responseStat.st_mode),
                "response destination becomes an owned regular file");

        const fs::path redirected = root.parent_path() /
            (root.filename().string() + "-redirected");
        fs::remove_all(redirected, ec);
        fs::create_directory_symlink(outside, redirected, ec);
        require(!ec, "plant control directory symlink");
        NSURL* redirectedURL = [NSURL fileURLWithPath:
            [NSString stringWithUTF8String:redirected.c_str()] isDirectory:YES];
        require(!MOSAICWriteControlPlist(redirectedURL, @"response.plist", payload, 4096) &&
                    MOSAICReadControlPlist(redirectedURL, @"victim.plist", 4096) == nil,
                "control I/O refuses redirected service directory");

        const fs::path anchorParent = root / "anchor-parent";
        const fs::path movedParent = root / "anchor-parent-moved";
        fs::create_directories(anchorParent / "invocation", ec);
        fs::create_directories(outside / "invocation", ec);
        { std::ofstream stream(anchorParent / "invocation" / "stdout"); stream << "guest-output"; }
        { std::ofstream stream(outside / "invocation" / "stdout"); stream << "host-secret"; }
        const int anchoredFD = open((anchorParent / "invocation").c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        require(anchoredFD >= 0, "anchor invocation directory before guest execution");
        fs::rename(anchorParent, movedParent, ec);
        require(!ec, "move invocation ancestor after anchoring");
        fs::create_directory_symlink(outside, anchorParent, ec);
        require(!ec, "replace invocation ancestor with hostile symlink");
        NSData* anchoredOutput = MOSAICReadControlDataAt(anchoredFD, @"stdout", 4096);
        close(anchoredFD);
        NSString* anchoredText = anchoredOutput == nil ? nil :
            [[NSString alloc] initWithData:anchoredOutput encoding:NSUTF8StringEncoding];
        require([anchoredText isEqualToString:@"guest-output"],
                "descriptor-anchored output read survives hostile ancestor replacement");

        fs::remove_all(root, ec);
        fs::remove_all(outside, ec);
        fs::remove(redirected, ec);
        std::cout << "mobile control-plane security contracts passed\n";
        return 0;
    }
}
