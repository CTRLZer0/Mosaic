// Mosaic — Win32 Foundation provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32FoundationProvider.h"

#include <cstdlib>
#include <iostream>
#include <string_view>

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
    namespace objc = mosaic::objc;
    namespace runtime = mosaic::runtime::detail;

    require(runtime::isWin32FoundationInstallName("@rpath/MY.framework/MY"),
            "MY is recognized as the Windows Foundation provider");
    require(runtime::isWin32FoundationInstallName("@rpath/MS.framework/MS"),
            "MS participates in the shared Foundation class surface");
    require(runtime::isWin32FoundationInstallName(
                "/System/Library/Frameworks/Foundation.framework/Foundation"),
            "Foundation install name is recognized");
    uint64_t classAddress = 0;
    bool handled = false;
    auto status = runtime::resolveWin32FoundationProviderSymbol(
        "_OBJC_CLASS_$_NSString", classAddress, handled);
    require(status && handled && classAddress != 0,
            "NSString class resolves through the Foundation provider");
    require(classAddress == reinterpret_cast<uint64_t>(objc::nativeClass("NSString")),
            "NSString identity is shared with libobjc2");

    void* nsObject = objc::nativeClass("NSObject");
    require(nsObject != nullptr && objc::isWindowsHostSubclassOf(
                reinterpret_cast<void*>(classAddress), nsObject),
            "NSString preserves the libobjc2 NSObject superclass");

    uint64_t metaAddress = 0;
    handled = false;
    status = runtime::resolveWin32FoundationProviderSymbol(
        "_OBJC_METACLASS_$_NSString", metaAddress, handled);
    require(status && handled && metaAddress != 0,
            "NSString metaclass resolves through the shared runtime");
    require(metaAddress == reinterpret_cast<uint64_t>(objc::nativeMetaClass("NSString")),
            "NSString metaclass identity is shared with libobjc2");
    uint64_t mutableAddress = 0;
    handled = false;
    status = runtime::resolveWin32FoundationProviderSymbol(
        "_OBJC_CLASS_$_NSMutableString", mutableAddress, handled);
    require(status && handled && mutableAddress != 0,
            "NSMutableString class resolves through the Foundation provider");
    require(objc::isWindowsHostSubclassOf(
                reinterpret_cast<void*>(mutableAddress),
                reinterpret_cast<void*>(classAddress)),
            "NSMutableString preserves the NSString superclass");

    uint64_t unknown = 0;
    handled = true;
    status = runtime::resolveWin32FoundationProviderSymbol(
        "_NSLog", unknown, handled);
    require(status && !handled && unknown == 0,
            "Foundation functions stay fail-closed until typed semantics exist");

    std::cout << "Win32 Foundation provider contracts passed\n";
    return 0;
}
