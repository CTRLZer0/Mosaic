// Mosaic — Win32 CoreFoundation runtime behavior contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32CoreFoundationRuntime.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iostream>
#include <string>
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

}  // namespace

int main() {
    namespace runtime = mosaic::runtime::detail;
    namespace exec = mosaic::exec;

    const auto cfData = runtime::win32CoreFoundationRuntimeData();
    require(cfData.arenaAddress != 0 && cfData.arenaSize != 0,
            "CoreFoundation guest arena is available");
    exec::AArch64HostCallBridge bridge;
    auto executor = exec::makeDynarmicAArch64GuestExecutor();
    require(executor != nullptr, "Dynarmic executor is available");

    alignas(8) std::array<uint8_t, 256> scratch{};
    const uint64_t scratchBase = reinterpret_cast<uint64_t>(scratch.data());
    std::vector<exec::AArch64GuestMemoryRegion> memory{
        bridge.memoryRegion(),
        {cfData.arenaAddress, reinterpret_cast<uint8_t*>(cfData.arenaAddress),
         cfData.arenaSize,
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
        {scratchBase, scratch.data(), scratch.size(),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
    };

    auto invoke = [&](std::string_view symbol,
                      std::initializer_list<uint64_t> arguments = {}) -> uint64_t {
        require(arguments.size() <= 8,
                "CoreFoundation call uses at most eight argument registers");
        uint64_t entry = 0;
        bool handled = false;
        auto status = runtime::bindWin32CoreFoundationSymbol(
            symbol, bridge, entry, handled);
        require(static_cast<bool>(status), "CoreFoundation symbol binds");
        require(handled && entry != 0,
                "CoreFoundation symbol is handled by the host runtime");
        memory[0] = bridge.memoryRegion();
        exec::AArch64GuestCall call;
        call.entryPoint = entry;
        size_t argumentIndex = 0;
        for (const uint64_t argument : arguments) {
            call.arguments[argumentIndex++] = argument;
        }
        call.argumentCount = argumentIndex;
        call.serviceDispatcher = &bridge;
        exec::AArch64GuestCallResult result;
        status = executor->invoke(call, memory, result);
        require(static_cast<bool>(status),
                "CoreFoundation trampoline executes through Dynarmic");
        return result.x0;
    };

    // CFString creation, UTF-16 access, and UTF-8 conversion.
    const uint64_t hello = runtime::win32CoreFoundationCreateString("Hello");
    require(hello != 0, "host CFString allocation succeeds");
    require(invoke("CFStringGetLength", {hello}) == 5,
            "CFStringGetLength returns the UTF-16 length");
    require(invoke("CFStringGetCharacterAtIndex", {hello, 1}) == 'e' &&
                invoke("CFStringGetCharacterAtIndex", {hello, 5}) == 0,
            "CFStringGetCharacterAtIndex reads UTF-16 code units");
    scratch.fill(0);
    require(invoke("CFStringGetCString",
                   {hello, scratchBase, scratch.size(), 0x08000100ULL}) == 1,
            "CFStringGetCString writes a UTF-8 string");
    require(std::string_view(reinterpret_cast<const char*>(scratch.data())) ==
                "Hello",
            "CFStringGetCString preserves string content");

    // CFEqual and CFHash over CFString contents.
    const uint64_t helloCopy = runtime::win32CoreFoundationCreateString("Hello");
    const uint64_t world = runtime::win32CoreFoundationCreateString("World");
    require(helloCopy != 0 && world != 0,
            "comparison CFStrings allocate");
    require(invoke("CFEqual", {hello, helloCopy}) == 1 &&
                invoke("CFEqual", {hello, world}) == 0,
            "CFEqual compares CFString contents");
    const uint64_t helloHash = invoke("CFHash", {hello});
    require(helloHash != 0 && helloHash == invoke("CFHash", {helloCopy}),
            "CFHash is stable for equal CFStrings");

    // CFArray creation, count, and indexed access.
    std::array<uint64_t, 2> arrayValues{hello, world};
    std::memcpy(scratch.data(), arrayValues.data(), sizeof(arrayValues));
    const uint64_t array =
        invoke("CFArrayCreate", {0, scratchBase, arrayValues.size(), 0});
    require(array != 0, "CFArrayCreate returns a CFArray");
    require(invoke("CFArrayGetCount", {array}) == arrayValues.size(),
            "CFArrayGetCount returns the element count");
    require(invoke("CFArrayGetValueAtIndex", {array, 0}) == hello &&
                invoke("CFArrayGetValueAtIndex", {array, 1}) == world &&
                invoke("CFArrayGetValueAtIndex", {array, 2}) == 0,
            "CFArrayGetValueAtIndex returns elements in order");
    const std::array<uint64_t, 2> hostArrayValues{hello, world};
    const uint64_t hostArray =
        runtime::win32CoreFoundationCreateArray(hostArrayValues);
    require(hostArray != 0 && invoke("CFArrayGetCount", {hostArray}) == 2 &&
                invoke("CFArrayGetValueAtIndex", {hostArray, 1}) == world,
            "host-created CFArray participates in CFArray accessors");

    // CFDictionary mutable create/add/get with value-equal CFString keys.
    const uint64_t dictionary =
        invoke("CFDictionaryCreateMutable", {0, 0, 0, 0});
    require(dictionary != 0,
            "CFDictionaryCreateMutable returns a CFDictionary");
    const uint64_t dictionaryKey =
        runtime::win32CoreFoundationCreateString("contract-key");
    const uint64_t dictionaryKeyLookup =
        runtime::win32CoreFoundationCreateString("contract-key");
    const uint64_t dictionaryValue =
        runtime::win32CoreFoundationCreateString("contract-value");
    require(dictionaryKey != 0 && dictionaryKeyLookup != 0 &&
                dictionaryValue != 0,
            "dictionary CFStrings allocate");
    invoke("CFDictionaryAddValue",
           {dictionary, dictionaryKey, dictionaryValue});
    require(invoke("CFDictionaryGetValue", {dictionary, dictionaryKey}) ==
                    dictionaryValue &&
                invoke("CFDictionaryGetValue", {dictionary, dictionaryKeyLookup}) ==
                    dictionaryValue &&
                invoke("CFDictionaryGetValue", {dictionary, world}) == 0,
            "CFDictionaryGetValue matches CFString keys by value");

    // CFPreferences app-scoped set/copy.
    const uint64_t preferencesKey =
        runtime::win32CoreFoundationCreateString("MosaicCFContractKey");
    const uint64_t preferencesValue =
        runtime::win32CoreFoundationCreateString("MosaicCFContractValue");
    const uint64_t preferencesApp = runtime::win32CoreFoundationCreateString(
        "org.mosaic.corefoundation.contract");
    require(preferencesKey != 0 && preferencesValue != 0 &&
                preferencesApp != 0,
            "preference CFStrings allocate");
    invoke("CFPreferencesSetValue",
           {preferencesKey, preferencesValue, preferencesApp, 0, 0});
    const uint64_t copiedPreference = invoke(
        "CFPreferencesCopyAppValue", {preferencesKey, preferencesApp});
    require(copiedPreference != 0,
            "CFPreferencesCopyAppValue returns a stored preference");
    require(invoke("CFEqual", {copiedPreference, preferencesValue}) == 1,
            "CFPreferencesCopyAppValue preserves the stored value");
    const uint64_t missingPreference = invoke(
        "CFPreferencesCopyAppValue",
        {runtime::win32CoreFoundationCreateString("MosaicCFMissingKey"),
         preferencesApp});
    require(missingPreference == 0,
            "CFPreferencesCopyAppValue returns nil for a missing key");

    std::cout << "Win32 CoreFoundation runtime contracts passed\n";
    return 0;
}
