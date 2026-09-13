// Mosaic — Win32 CoreServices provider contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32CoreServicesProvider.h"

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
    require(runtime::isWin32CoreServicesInstallName("@rpath/MJ.framework/MJ"),
            "MJ is recognized as CoreServices");
    require(runtime::isWin32CoreServicesInstallName(
                "/System/Library/Frameworks/CoreServices.framework/CoreServices"),
            "CoreServices install name is recognized");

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
        auto status = runtime::bindWin32CoreServicesProviderSymbol(
            symbol, bridge, entry, handled);
        require(status && handled && entry != 0, "CoreServices symbol binds");
        memory[0] = bridge.memoryRegion();
        mosaic::exec::AArch64GuestCall call;
        call.entryPoint = entry;
        call.arguments = args;
        call.argumentCount = args.size();
        call.serviceDispatcher = &bridge;
        mosaic::exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        if (!status) std::cerr << symbol << ": " << status.message << '\n';
        require(static_cast<bool>(status), "CoreServices trampoline executes");
        return result.x0;
    };

    const char16_t leftText[] = u"alpha";
    const char16_t rightText[] = u"beta";
    std::memcpy(scratch.data(), leftText, sizeof(leftText) - sizeof(char16_t));
    std::memcpy(scratch.data() + 64, rightText,
                sizeof(rightText) - sizeof(char16_t));
    const uint64_t equivalent = addressOf(scratch, 128);
    const uint64_t order = addressOf(scratch, 132);
    constexpr uint64_t standardOptions = (1U << 1) | (1U << 2);
    require(invoke("_UCCompareTextDefault",
                   {standardOptions, addressOf(scratch, 0), 5,
                    addressOf(scratch, 64), 4, equivalent, order}) == 0,
            "UCCompareTextDefault succeeds");
    int32_t orderValue = 0;
    std::memcpy(&orderValue, scratch.data() + 132, sizeof(orderValue));
    require(scratch[128] == 0 && orderValue < 0,
            "alpha sorts before beta");

    const uint64_t collatorOut = addressOf(scratch, 144);
    require(invoke("_UCCreateCollator",
                   {0, 0, standardOptions, collatorOut}) == 0,
            "UCCreateCollator succeeds");
    uint64_t collator = 0;
    std::memcpy(&collator, scratch.data() + 144, sizeof(collator));
    require(collator != 0, "collator handle is non-null");

    const uint64_t actualSize = addressOf(scratch, 152);
    const uint64_t keyBuffer = addressOf(scratch, 256);
    const uint64_t tooSmall = invoke("_UCGetCollationKey",
        {collator, addressOf(scratch, 0), 5, 1, actualSize, keyBuffer});
    require(static_cast<int32_t>(tooSmall) == -29506,
            "small collation-key buffer reports kCollateBufferTooSmall");
    uint64_t requiredValues = 0;
    std::memcpy(&requiredValues, scratch.data() + 152, sizeof(requiredValues));
    require(requiredValues > 4, "collation-key size is reported in values");

    require(invoke("_UCGetCollationKey",
                   {collator, addressOf(scratch, 0), 5, 256,
                    actualSize, keyBuffer}) == 0,
            "UCGetCollationKey succeeds");
    uint64_t keyHeader[2]{};
    std::memcpy(keyHeader, scratch.data() + 256, sizeof(keyHeader));
    require(keyHeader[0] == standardOptions && keyHeader[1] != 0,
            "64-bit Carbon collation-key header is preserved");

    const char16_t file2[] = u"file2";
    const char16_t file10[] = u"file10";
    std::memcpy(scratch.data() + 1024, file2, sizeof(file2) - sizeof(char16_t));
    std::memcpy(scratch.data() + 1088, file10, sizeof(file10) - sizeof(char16_t));
    constexpr uint64_t filenameOptions =
        (1U << 1) | (1U << 2) | (1U << 3) |
        (1U << 15) | (1U << 16) | (1U << 17);
    scratch[128] = 0;
    std::memset(scratch.data() + 132, 0, sizeof(int32_t));
    require(invoke("_UCCompareTextDefault",
                   {filenameOptions, addressOf(scratch, 1024), 5,
                    addressOf(scratch, 1088), 6, equivalent, order}) == 0,
            "numeric Carbon comparison succeeds");
    std::memcpy(&orderValue, scratch.data() + 132, sizeof(orderValue));
    require(orderValue < 0, "file2 sorts before file10 with numeric collation");

    const uint64_t lsErrorOut = addressOf(scratch, 2000);
    std::memset(scratch.data() + 2000, 0xff, sizeof(uint64_t));
    require(invoke("_LSCopyDefaultApplicationURLForURL", {0, 0, lsErrorOut}) == 0,
            "LaunchServices reports no Darwin application association");
    uint64_t lsError = ~uint64_t{0};
    std::memcpy(&lsError, scratch.data() + 2000, sizeof(lsError));
    require(lsError == 0, "LaunchServices clears the optional CFError output");

    const uint64_t eventStream = invoke("_FSEventStreamCreate",
        {0, 0x1111, 0x2222, 0x3333, 0, 0});
    require(eventStream != 0, "FSEventStreamCreate returns a stable stream handle");
    require(invoke("_FSEventStreamStart", {eventStream}) == 1,
            "FSEventStreamStart activates a valid stream");
    require(invoke("_FSEventStreamGetLatestEventId", {eventStream}) != 0,
            "FSEvent stream exposes a coherent event id");
    require(invoke("_FSEventsGetCurrentEventId", {}) != 0,
            "FSEvents global event id is available");
    require(invoke("_FSEventStreamStop", {eventStream}) == 0,
            "FSEventStreamStop succeeds");
    require(invoke("_FSEventStreamInvalidate", {eventStream}) == 0,
            "FSEventStreamInvalidate succeeds");
    require(invoke("_FSEventStreamStart", {eventStream}) == 0,
            "invalidated FSEvent stream cannot restart");
    require(invoke("_FSEventStreamRelease", {eventStream}) == 0,
            "FSEventStreamRelease disposes the stream");

    uint64_t unknown = 0;
    bool handled = true;
    auto status = runtime::bindWin32CoreServicesProviderSymbol(
        "_DefinitelyMissingCoreServicesSymbol", bridge, unknown, handled);
    require(status && !handled && unknown == 0,
            "unknown CoreServices symbols stay fail-closed");

    std::cout << "Win32 CoreServices provider contracts passed\n";
    return 0;
}
