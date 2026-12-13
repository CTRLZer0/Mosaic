// Mosaic ? Win32 Security provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32CoreFoundationRuntime.h"
#include "windows/Win32SecurityProvider.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string_view>
#include <vector>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>

namespace {
void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}
uint64_t addressOf(std::array<uint8_t, 4096>& memory, size_t offset) {
    return reinterpret_cast<uint64_t>(memory.data() + offset);
}
}

int main() {
    namespace runtime = mosaic::runtime::detail;
    require(runtime::isWin32SecurityInstallName("@rpath/MU.framework/MU"),
            "MU is recognized as Security");
    require(runtime::isWin32SecurityInstallName(
                "/System/Library/Frameworks/Security.framework/Security"),
            "Security install name is recognized");

    mosaic::exec::AArch64HostCallBridge bridge;
    auto executor = mosaic::exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");

    std::array<uint8_t, 4096> scratch{};
    std::vector<mosaic::exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {reinterpret_cast<uint64_t>(scratch.data()), scratch.data(), scratch.size(),
         mosaic::exec::GuestMemoryAccess::Read | mosaic::exec::GuestMemoryAccess::Write}};

    auto invoke = [&](std::string_view symbol, std::array<uint64_t, 8> args) {
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32SecurityProviderSymbol(symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "Security symbol binds");
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "Security trampoline executes");
        return static_cast<int32_t>(result.x0);
    };

    const auto securityData = runtime::win32SecurityRuntimeData();
    require(securityData.address != 0 && securityData.size >= 11 * sizeof(uint64_t),
            "Security publishes stable Keychain data slots");

    for (const auto symbol : {"_kSecAttrAccount", "_kSecAttrProtocol",
                              "_kSecClass", "_kSecClassInternetPassword",
                              "_kSecReturnData", "_kSecValueData"}) {
        uint64_t address = 0;
        bool handled = false;
        auto status = runtime::resolveWin32SecurityProviderSymbol(
            symbol, address, handled);
        require(status && handled && address != 0,
                "Security Keychain data symbol resolves");
        uint64_t value = 0;
        std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(value));
        require(value != 0, "Security Keychain data slot contains a CFStringRef");
    }

    const uint64_t query = runtime::win32CoreFoundationCreateOpaque();
    const uint64_t keychainOut = addressOf(scratch, 48);
    const uint64_t keychainSentinel = 0x1111222233334444ULL;
    std::memcpy(scratch.data() + 48, &keychainSentinel, sizeof(keychainSentinel));
    require(invoke("_SecItemCopyMatching", {query, keychainOut}) == -25300,
            "SecItemCopyMatching reports errSecItemNotFound without a host credential");
    uint64_t keychainResult = keychainSentinel;
    std::memcpy(&keychainResult, scratch.data() + 48, sizeof(keychainResult));
    require(keychainResult == 0, "SecItemCopyMatching clears an unavailable result");

    const uint64_t requirementText = runtime::win32CoreFoundationCreateString(
        "entitlement[\"com.apple.security.app-sandbox\"] exists", true);
    const uint64_t requirementOut = addressOf(scratch, 0);
    require(invoke("_SecRequirementCreateWithString",
                   {requirementText, 0, requirementOut}) == 0,
            "SecRequirementCreateWithString succeeds");
    uint64_t requirement = 0;
    std::memcpy(&requirement, scratch.data(), sizeof(requirement));
    require(requirement != 0, "requirement handle is non-null");

    const uint64_t missingURL = runtime::win32CoreFoundationCreateURL(
        "Z:/mosaic/security-provider/definitely-missing", true);
    const uint64_t codeOut = addressOf(scratch, 16);
    require(invoke("_SecStaticCodeCreateWithPath", {missingURL, 0, codeOut}) == 0,
            "SecStaticCodeCreateWithPath creates an opaque code reference");
    uint64_t code = 0;
    std::memcpy(&code, scratch.data() + 16, sizeof(code));
    require(code != 0, "static-code handle is non-null");

    const uint64_t errorOut = addressOf(scratch, 32);
    const uint64_t sentinel = 0xfeedfacecafebeefULL;
    std::memcpy(scratch.data() + 32, &sentinel, sizeof(sentinel));
    const int32_t validity = invoke("_SecStaticCodeCheckValidityWithErrors",
                                    {code, 0, requirement, errorOut});
    require(validity != 0, "missing code cannot satisfy a requirement");
    uint64_t error = sentinel;
    std::memcpy(&error, scratch.data() + 32, sizeof(error));
    require(error == 0, "unsupported CFError details are cleared safely");

    uint64_t unknown = 0;
    bool handled = true;
    auto status = runtime::bindWin32SecurityProviderSymbol(
        "_DefinitelyMissingSecuritySymbol", bridge, unknown, handled);
    require(status && !handled && unknown == 0,
            "unknown Security symbols stay fail-closed");

    const uint64_t authorizationOut = addressOf(scratch, 256);
    require(invoke("_AuthorizationCreate", {0, 0, 0, authorizationOut}) == 0,
            "AuthorizationCreate succeeds with an opaque handle");
    uint64_t authorization = 0;
    std::memcpy(&authorization, scratch.data() + 256, sizeof(authorization));
    require(authorization != 0, "authorization handle is non-null");

    const uint64_t formOut = addressOf(scratch, 288);
    require(invoke("_AuthorizationMakeExternalForm", {authorization, formOut}) == 0,
            "AuthorizationMakeExternalForm succeeds");
    uint64_t externalToken = 0;
    std::memcpy(&externalToken, scratch.data() + 288, sizeof(externalToken));
    require(externalToken == authorization,
            "external form carries the opaque authorization token");

    const uint64_t rightsOut = addressOf(scratch, 320);
    const uint64_t rightsSentinel = 0xaaaabbbbccccddddULL;
    std::memcpy(scratch.data() + 320, &rightsSentinel, sizeof(rightsSentinel));
    require(invoke("_AuthorizationCopyRights", {authorization, 0, 0, 0, rightsOut}) ==
                -60005,
            "AuthorizationCopyRights fails closed with errAuthorizationDenied");
    uint64_t copiedRights = rightsSentinel;
    std::memcpy(&copiedRights, scratch.data() + 320, sizeof(copiedRights));
    require(copiedRights == 0, "denied rights output is cleared");

    const uint64_t rightOut = addressOf(scratch, 352);
    require(invoke("_AuthorizationRightGet", {0, rightOut}) == -60005,
            "AuthorizationRightGet reports an undefined right");
    require(invoke("_AuthorizationRightSet", {authorization, 0, 0, 0, 0, 0}) == 0,
            "AuthorizationRightSet is an inert success");

    require(invoke("_AuthorizationFree", {authorization, 0}) == 0,
            "AuthorizationFree releases the opaque handle");
    require(invoke("_AuthorizationFree", {authorization, 0}) == -60002,
            "AuthorizationFree rejects a stale handle");

    std::cout << "Win32 Security provider contracts passed\n";
    return 0;
}
