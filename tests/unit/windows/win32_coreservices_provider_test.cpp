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
#include <mosaic/exec/DarwinBridgeABI.h>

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
        require(status && handled && entry != 0,
                "CoreServices symbol binds: " + std::string(symbol) + " (" +
                    status.message + ")");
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

    // ---- Spotlight metadata: an indexing-disabled store -----------------
    const uint64_t query = invoke("_MDQueryCreate", {0, 0, 0, 0});
    require(query != 0, "MDQueryCreate returns an opaque query handle");
    require(invoke("_MDQueryExecute", {query, 0}) == 1,
            "MDQueryExecute succeeds against the empty store");
    require(invoke("_MDQueryGetResultCount", {query}) == 0,
            "the empty store reports zero results");
    require(invoke("_MDQueryGetResultAtIndex", {query, 0}) == 0,
            "the empty store exposes no result at any index");
    require(invoke("_MDItemCopyAttribute", {0, 0}) == 0,
            "MDItemCopyAttribute returns NULL without an item");
    require(invoke("_MDItemCopyAttributes", {0, 0}) == 0,
            "MDItemCopyAttributes returns NULL without an item");
    require(invoke("_MDItemCopyAttributesBulk", {0, 0}) == 0,
            "MDItemCopyAttributesBulk returns NULL for the empty store");
    require(invoke("_MDQueryGetAttributeValueOfResultAtIndex", {query, 0, 0}) == 0,
            "no attribute value exists without a result");
    // MDQueryStop/EnableUpdates/DisableUpdates are void-returning; binding and
    // executing them is the contract we can assert without inventing a value.
    invoke("_MDQueryStop", {query});
    invoke("_MDQueryEnableUpdates", {query});
    invoke("_MDQueryDisableUpdates", {query});
    require(invoke("_MDItemCopyAttributeNames", {0}) != 0,
            "MDItemCopyAttributeNames returns an empty CFArray");
    require(invoke("_MDQueryGetIndexOfResult", {query, 0}) == ~uint64_t{0},
            "MDQueryGetIndexOfResult reports kCFNotFound in the empty store");
    require(invoke("_MDQueryGetCountOfResultsWithAttributeValue",
                   {query, 0, 0}) == 0,
            "MDQuery result counts stay zero in the empty store");
    invoke("__MDItemMarkAsUsedWithURL", {0, 0});
    require(invoke("_UTTypeCreateAllIdentifiersForTag", {0, 0, 0}) != 0,
            "UTTypeCreateAllIdentifiersForTag returns an empty CFArray");
    require(invoke("__UTTypeCopyPedigree", {0}) == 0,
            "UTTypeCopyPedigree returns NULL without a type database");

    uint64_t pathSlot = 0;
    bool dataHandled = false;
    auto dataStatus = runtime::resolveWin32CoreServicesDataSymbol(
        "_kMDItemPath", pathSlot, dataHandled);
    require(dataStatus && dataHandled && pathSlot != 0,
            "kMDItemPath resolves to a provider data slot");
    uint64_t pathString = 0;
    std::memcpy(&pathString, reinterpret_cast<const void*>(pathSlot),
                sizeof(pathString));
    require(pathString != 0, "kMDItemPath carries a CFString attribute name");

    uint64_t repeatedSlot = 0;
    bool repeatedHandled = false;
    require(runtime::resolveWin32CoreServicesDataSymbol(
                "_kMDItemPath", repeatedSlot, repeatedHandled) &&
                repeatedHandled && repeatedSlot == pathSlot,
            "the kMDItemPath slot is stable across images");

    for (const char* key : {"_kMDQueryDidFinishNotification",
                            "_kMDQueryDidUpdateNotification",
                            "_kMDQueryUpdateAddedItems",
                            "_kMDQueryUpdateChangedItems",
                            "_kMDQueryUpdateRemovedItems"}) {
        uint64_t keySlot = 0;
        bool keyHandled = false;
        const auto keyStatus = runtime::resolveWin32CoreServicesDataSymbol(
            key, keySlot, keyHandled);
        require(keyStatus && keyHandled && keySlot != 0,
                "MDQuery notification and update keys resolve to data slots");
        uint64_t slotValue = 1;
        std::memcpy(&slotValue, reinterpret_cast<const void*>(keySlot),
                    sizeof(slotValue));
        require(slotValue == 0,
                "unpublished MDQuery key slots hold the documented NULL value");
    }

    uint64_t unknownSlot = 0;
    bool unknownDataHandled = true;
    require(runtime::resolveWin32CoreServicesDataSymbol(
                "_kMDItemNotARealKey", unknownSlot, unknownDataHandled) &&
                !unknownDataHandled && unknownSlot == 0,
            "unknown CoreServices data symbols stay fail-closed");

    const auto requireSpotlightABI =
        [](std::string_view symbol,
           mosaic::exec::TranslatedBridgeValueClass result,
           size_t argumentCount) {
            const auto abi = mosaic::exec::darwinBridgeABIForSymbol(symbol);
            require(mosaic::exec::validTranslatedBridgeABI(abi),
                    "Spotlight ABI entry is a valid contract");
            require(abi.callingConvention ==
                        mosaic::exec::TranslatedBridgeCallingConvention::DarwinC,
                    "Spotlight ABI entry is a Darwin C contract");
            require(abi.result == result && abi.argumentCount == argumentCount,
                    "Spotlight ABI matches the documented prototype");
        };
    requireSpotlightABI("_MDItemCopyAttribute",
                        mosaic::exec::TranslatedBridgeValueClass::GPR, 2);
    requireSpotlightABI("_MDItemCopyAttributes",
                        mosaic::exec::TranslatedBridgeValueClass::GPR, 2);
    requireSpotlightABI("_MDItemCopyAttributesBulk",
                        mosaic::exec::TranslatedBridgeValueClass::GPR, 2);
    requireSpotlightABI("_MDQueryCreate",
                        mosaic::exec::TranslatedBridgeValueClass::GPR, 4);
    requireSpotlightABI("_MDQueryExecute",
                        mosaic::exec::TranslatedBridgeValueClass::GPR, 2);
    requireSpotlightABI("_MDQueryGetResultCount",
                        mosaic::exec::TranslatedBridgeValueClass::GPR, 1);
    requireSpotlightABI("_MDQueryGetResultAtIndex",
                        mosaic::exec::TranslatedBridgeValueClass::GPR, 2);
    requireSpotlightABI("_MDQueryGetAttributeValueOfResultAtIndex",
                        mosaic::exec::TranslatedBridgeValueClass::GPR, 3);
    requireSpotlightABI("_MDQueryStop",
                        mosaic::exec::TranslatedBridgeValueClass::Void, 1);
    requireSpotlightABI("_MDQueryEnableUpdates",
                        mosaic::exec::TranslatedBridgeValueClass::Void, 1);
    requireSpotlightABI("_MDQueryDisableUpdates",
                        mosaic::exec::TranslatedBridgeValueClass::Void, 1);

    uint64_t unknown = 0;
    bool handled = true;
    auto status = runtime::bindWin32CoreServicesProviderSymbol(
        "_DefinitelyMissingCoreServicesSymbol", bridge, unknown, handled);
    require(status && !handled && unknown == 0,
            "unknown CoreServices symbols stay fail-closed");

    std::cout << "Win32 CoreServices provider contracts passed\n";
    return 0;
}
