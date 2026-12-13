// Mosaic — Win32 PackageKit provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32PackageKitProvider.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string_view>
#include <vector>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
}

int main() {
    namespace runtime = mosaic::runtime::detail;
    namespace objc = mosaic::objc;

    require(runtime::isWin32PackageKitInstallName(
                "/System/Library/PrivateFrameworks/PackageKit.framework/Versions/A/PackageKit"),
            "PackageKit install name is recognized");
    require(runtime::isWin32PackageKitInstallName("@rpath/MPK.framework/MPK"),
            "MPK provider identity is recognized");

    constexpr std::array<std::string_view, 5> kClasses{
        "PKBundleComponentVersion",
        "PKInstallClient",
        "PKInstallRequest",
        "PKPackage",
        "PKPackageSpecifier",
    };
    for (const auto className : kClasses) {
        const std::string classSymbol = "_OBJC_CLASS_$_" + std::string(className);
        uint64_t address = 0;
        bool handled = false;
        auto status = runtime::resolveWin32PackageKitProviderSymbol(
            classSymbol, address, handled);
        if (!status || !handled || address == 0) {
            std::cerr << "resolve " << classSymbol << ": ok=" << static_cast<bool>(status)
                      << " code=" << static_cast<int>(status.code)
                      << " message=" << status.message
                      << " handled=" << handled
                      << " address=" << address << '\n';
        }
        require(status && handled && address != 0,
                "PackageKit class resolves through the Win32 provider");
        require(address ==
                    reinterpret_cast<uint64_t>(objc::nativeClass(className)),
                "PackageKit class identity is owned by libobjc2");

        const std::string metaSymbol =
            "_OBJC_METACLASS_$_" + std::string(className);
        address = 0;
        handled = false;
        status = runtime::resolveWin32PackageKitProviderSymbol(
            metaSymbol, address, handled);
        require(status && handled && address != 0,
                "PackageKit metaclass resolves through the Win32 provider");
        require(address ==
                    reinterpret_cast<uint64_t>(objc::nativeMetaClass(className)),
                "PackageKit metaclass identity is owned by libobjc2");
    }

    uint64_t domainSlot = 0;
    bool handled = false;
    auto status = runtime::resolveWin32PackageKitProviderSymbol(
        "_PKInstallErrorDomain", domainSlot, handled);
    require(status && handled && domainSlot != 0,
            "PKInstallErrorDomain resolves as guest data");
    uint64_t domain = 0;
    std::memcpy(&domain, reinterpret_cast<void*>(domainSlot), sizeof(domain));
    require(domain != 0, "PKInstallErrorDomain slot contains an NSString");

    uint64_t unknown = 0;
    handled = true;
    status = runtime::resolveWin32PackageKitProviderSymbol(
        "_DefinitelyMissingPackageKitSymbol", unknown, handled);
    require(status && !handled && unknown == 0,
            "unknown PackageKit symbols stay fail-closed");

    // Conservative fallback: a package keeps its URL, preflight succeeds, and
    // every other message answers nil instead of crashing.
    std::array<uint8_t, 4096> scratch{};
    mosaic::exec::AArch64HostCallBridge bridge;
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(), scratch.size(),
         mosaic::exec::GuestMemoryAccess::Read |
             mosaic::exec::GuestMemoryAccess::Write}};
    mosaic::exec::AArch64GuestServiceCallFrame frame;
    frame.memory = memory;

    uint64_t packageClass = 0;
    handled = false;
    status = runtime::resolveWin32PackageKitProviderSymbol(
        "_OBJC_CLASS_$_PKPackage", packageClass, handled);
    require(status && handled, "PKPackage class resolves for dispatch");

    frame.generalPurpose[0] = packageClass;
    frame.generalPurpose[1] = objc::internSelector("packageWithURL:");
    frame.generalPurpose[2] = 0x1234;
    bool messageHandled = false;
    status = runtime::dispatchWin32PackageKitMessage(frame, messageHandled);
    require(status && messageHandled && frame.generalPurpose[0] != 0,
            "PKPackage +packageWithURL: creates a package");
    const uint64_t package = frame.generalPurpose[0];

    frame = mosaic::exec::AArch64GuestServiceCallFrame{};
    frame.memory = memory;
    frame.generalPurpose[0] = package;
    frame.generalPurpose[1] = objc::internSelector("fileURL");
    messageHandled = false;
    status = runtime::dispatchWin32PackageKitMessage(frame, messageHandled);
    require(status && messageHandled && frame.generalPurpose[0] == 0x1234,
            "PKPackage -fileURL returns the retained URL");

    frame = mosaic::exec::AArch64GuestServiceCallFrame{};
    frame.memory = memory;
    frame.generalPurpose[0] = package;
    frame.generalPurpose[1] = objc::internSelector("definitelyUnknownSelector");
    messageHandled = false;
    status = runtime::dispatchWin32PackageKitMessage(frame, messageHandled);
    require(status && messageHandled && frame.generalPurpose[0] == 0,
            "unknown PackageKit messages answer nil");

    std::cout << "Win32 PackageKit provider contracts passed\n";
    return 0;
}
