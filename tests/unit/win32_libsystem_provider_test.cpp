// Mosaic — Win32 libSystem provider adapter contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32LibSystemProvider.h"

#include <cstdlib>
#include <iostream>
#include <string_view>

#include <mosaic/exec/AArch64HostCallBridge.h>

namespace {

void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}

}  // namespace

int main() {
    namespace exec = mosaic::exec;
    namespace runtime = mosaic::runtime::detail;

    require(runtime::isWin32LibSystemInstallName("/usr/lib/libSystem.B.dylib"),
            "Darwin libSystem install name is recognized");
    require(runtime::isWin32LibSystemInstallName("@rpath/MSys.framework/MSys"),
            "MSys facade install name is recognized");
    require(!runtime::isWin32LibSystemInstallName("/usr/lib/libobjc.A.dylib"),
            "non-libSystem provider is rejected");

    auto state = runtime::makeWin32LibSystemProviderState();
    require(state != nullptr, "libSystem provider state is created");
    exec::AArch64HostCallBridge bridge;
    uint64_t guestAddress = 0;
    bool handled = false;

    auto status = runtime::bindWin32LibSystemProviderSymbol(
        "_exit", bridge, state, guestAddress, handled);
    require(status && handled && guestAddress != 0,
            "Mach-O _exit binds after Darwin symbol normalization");

    handled = true;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "__exit", bridge, state, guestAddress, handled);
    require(status && !handled && guestAddress == 0,
            "different __exit identity is not accidentally matched");

    handled = false;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "___stack_chk_fail", bridge, state, guestAddress, handled);
    require(status && handled && guestAddress != 0,
            "stack protector failure remains a typed libSystem bridge");

    handled = false;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "___chkstk_darwin", bridge, state, guestAddress, handled);
    require(status && handled && guestAddress != 0,
            "Darwin stack probe binds as a translated intrinsic");
    const auto probeABI = bridge.abiFor("___chkstk_darwin");
    require(probeABI.has_value() && probeABI->callingConvention ==
                exec::TranslatedBridgeCallingConvention::Unspecified,
            "Darwin stack probe does not pretend to use the C ABI");

    const auto providerData = runtime::win32LibSystemProviderData(state);
    require(providerData.heapAddress != 0 && providerData.heapSize >= 64U * 1024U * 1024U,
            "libSystem exposes a mapped translated guest heap");

    for (const std::string_view symbol : {
             "_malloc", "_calloc", "_realloc", "_free", "_aligned_alloc",
             "_memcpy", "_memmove", "_memset", "_memcmp", "_memchr",
             "_bzero", "_strlen", "_strcmp", "_fflush", "___assert_rtn",
             "_pthread_rwlock_rdlock", "_pthread_rwlock_wrlock",
             "_pthread_rwlock_unlock", "_snprintf"}) {
        handled = false;
        guestAddress = 0;
        status = runtime::bindWin32LibSystemProviderSymbol(
            symbol, bridge, state, guestAddress, handled);
        if (!(status && handled && guestAddress != 0)) {
            std::cerr << "failure: runtime-C primitive did not bind: " << symbol
                      << " status=" << status.message << " handled=" << handled << '\n';
            return 1;
        }
    }

    handled = true;
    guestAddress = 0;
    status = runtime::bindWin32LibSystemProviderSymbol(
        "_mosaic_not_libsystem", bridge, state, guestAddress, handled);
    require(status && !handled && guestAddress == 0,
            "unknown libSystem symbols remain fail-closed");

    std::cout << "Win32 libSystem provider contracts passed\n";
    return 0;
}
