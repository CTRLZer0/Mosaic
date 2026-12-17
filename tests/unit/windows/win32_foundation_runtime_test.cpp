// Mosaic — Win32 Foundation runtime behavior contracts.
// SPDX-License-Identifier: AGPL-3.0-only
#include "windows/Win32FoundationRuntime.h"
#include "windows/Win32FoundationProvider.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/objc/RuntimeBridge.h>

namespace {

void require(bool condition, std::string_view message) {
    if (condition) return;
    std::cerr << "failure: " << message << '\n';
    std::exit(1);
}

void setVectorDouble(mosaic::exec::AArch64GuestServiceCallFrame& frame,
                     size_t index, double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    frame.vectors[index][0] = bits;
    frame.vectors[index][1] = 0;
}

double getVectorDouble(const mosaic::exec::AArch64GuestServiceCallFrame& frame,
                       size_t index) {
    double value = 0.0;
    std::memcpy(&value, &frame.vectors[index][0], sizeof(value));
    return value;
}

}  // namespace

int main() {
    namespace runtime = mosaic::runtime::detail;
    namespace objc = mosaic::objc;
    namespace exec = mosaic::exec;

    const uint64_t foundationInit = runtime::win32FoundationStringConstant("warmup");
    require(foundationInit != 0, "Win32 Foundation host classes initialize");

    auto resolveClass = [&](std::string_view className) -> uint64_t {
        std::string symbol = "_OBJC_CLASS_$_";
        symbol += className;
        uint64_t token = 0;
        bool handled = false;
        auto status = runtime::resolveWin32FoundationProviderSymbol(
            symbol, token, handled);
        require(static_cast<bool>(status) && handled && token != 0,
                "Foundation class resolves through the Win32 provider");
        return token;
    };

    const uint64_t nsMutableStringClass = resolveClass("NSMutableString");
    const uint64_t nsArrayClass = resolveClass("NSArray");
    const uint64_t nsMutableArrayClass = resolveClass("NSMutableArray");
    const uint64_t nsOrderedSetClass = resolveClass("NSOrderedSet");
    const uint64_t nsMutableOrderedSetClass = resolveClass("NSMutableOrderedSet");
    const uint64_t nsIndexSetClass = resolveClass("NSIndexSet");
    const uint64_t nsMutableIndexSetClass = resolveClass("NSMutableIndexSet");
    const uint64_t nsMutableDictionaryClass = resolveClass("NSMutableDictionary");
    const uint64_t nsBundleClass = resolveClass("NSBundle");
    const uint64_t nsURLClass = resolveClass("NSURL");
    const uint64_t nsDataClass = resolveClass("NSData");
    const uint64_t nsNotificationClass = resolveClass("NSNotification");
    const uint64_t nsNotificationCenterClass =
        resolveClass("NSNotificationCenter");
    const uint64_t nsRunLoopClass = resolveClass("NSRunLoop");
    const uint64_t nsTimerClass = resolveClass("NSTimer");
    const uint64_t nsDateClass = resolveClass("NSDate");
    const uint64_t nsLocaleClass = resolveClass("NSLocale");
    const uint64_t nsDateFormatterClass = resolveClass("NSDateFormatter");
    const uint64_t nsUserDefaultsClass = resolveClass("NSUserDefaults");
    const uint64_t nsNullClass = resolveClass("NSNull");
    const uint64_t nsValueTransformerClass = resolveClass("NSValueTransformer");
    const uint64_t nsFileManagerClass = resolveClass("NSFileManager");
    const uint64_t nsFileHandleClass = resolveClass("NSFileHandle");
    const uint64_t nsProcessInfoClass = resolveClass("NSProcessInfo");

    std::array<uint8_t, 512> scratch{};
    std::array<uint64_t, 32> stack{};
    std::array<uint64_t, 64> objects{};
    const uint64_t scratchBase = reinterpret_cast<uint64_t>(scratch.data());
    const uint64_t stackBase = reinterpret_cast<uint64_t>(stack.data());
    const uint64_t objectsBase = reinterpret_cast<uint64_t>(objects.data());
    constexpr size_t kErrorSlotIndex = 63;
    const uint64_t errorPointer =
        objectsBase + kErrorSlotIndex * sizeof(uint64_t);
    std::array<exec::AArch64GuestMemoryRegion, 3> memory{{
        {scratchBase, scratch.data(), scratch.size(),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
        {stackBase, reinterpret_cast<uint8_t*>(stack.data()), sizeof(stack),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
        {objectsBase, reinterpret_cast<uint8_t*>(objects.data()), sizeof(objects),
         exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write},
    }};

    exec::AArch64GuestServiceCallFrame frame;
    frame.memory = memory;
    auto invoke = [&](uint64_t receiver, std::string_view selector,
                      std::initializer_list<uint64_t> arguments = {},
                      uint64_t stackPointer = 0) -> uint64_t {
        require(arguments.size() <= 6,
                "Foundation contract call uses at most six argument registers");
        frame = {};
        frame.memory = memory;
        frame.generalPurpose[0] = receiver;
        frame.generalPurpose[1] = objc::internSelector(selector);
        size_t registerIndex = 2;
        for (const uint64_t argument : arguments) {
            frame.generalPurpose[registerIndex++] = argument;
        }
        frame.stackPointer = stackPointer;
        bool handled = false;
        auto status = runtime::dispatchWin32FoundationMessage(frame, handled);
        require(static_cast<bool>(status),
                "Foundation message dispatch succeeds");
        require(handled, std::string("Foundation message is handled by the host runtime: ") +
                             std::string(selector));
        return frame.generalPurpose[0];
    };

    auto invokeWithVector =
        [&](uint64_t receiver, std::string_view selector,
            std::initializer_list<double> vectorArguments,
            std::initializer_list<uint64_t> arguments = {},
            uint64_t stackPointer = 0) -> uint64_t {
        require(arguments.size() <= 6,
                "Foundation contract call uses at most six argument registers");
        require(vectorArguments.size() <= frame.vectors.size(),
                "Foundation contract call uses mapped vector registers");
        frame = {};
        frame.memory = memory;
        frame.generalPurpose[0] = receiver;
        frame.generalPurpose[1] = objc::internSelector(selector);
        size_t registerIndex = 2;
        for (const uint64_t argument : arguments) {
            frame.generalPurpose[registerIndex++] = argument;
        }
        size_t vectorIndex = 0;
        for (const double value : vectorArguments) {
            setVectorDouble(frame, vectorIndex++, value);
        }
        frame.stackPointer = stackPointer;
        bool handled = false;
        auto status = runtime::dispatchWin32FoundationMessage(frame, handled);
        require(static_cast<bool>(status),
                "Foundation message dispatch succeeds");
        require(handled, std::string("Foundation message is handled by the host runtime: ") +
                             std::string(selector));
        return frame.generalPurpose[0];
    };

    auto hostString = [&](std::string_view text) -> uint64_t {
        const uint64_t token = runtime::win32FoundationStringConstant(text);
        require(token != 0, "host string object allocation succeeds");
        return token;
    };

    auto stringText = [&](uint64_t token) -> std::string {
        std::string value;
        require(runtime::win32FoundationStringValue(frame, token, value),
                "Foundation string value is readable");
        return value;
    };

    // NSOrderedSet / NSMutableOrderedSet: factory, order, deduplication.
    const uint64_t orderedAlpha = hostString("alpha");
    const uint64_t orderedBeta = hostString("beta");
    const uint64_t orderedGamma = hostString("gamma");
    objects.fill(0);
    objects[0] = orderedAlpha;
    objects[1] = orderedBeta;
    objects[2] = orderedGamma;
    const uint64_t orderedSource = invoke(
        nsArrayClass, "arrayWithObjects:count:", {objectsBase, 3});
    require(orderedSource != 0, "NSArray factory prepares ordered-set input");
    const uint64_t orderedSet = invoke(
        nsOrderedSetClass, "orderedSetWithArray:", {orderedSource});
    require(orderedSet != 0, "NSOrderedSet orderedSetWithArray: returns an object");
    require(invoke(orderedSet, "count") == 3,
            "NSOrderedSet preserves all elements from the factory input");
    require(invoke(orderedSet, "objectAtIndex:", {0}) == orderedAlpha &&
                invoke(orderedSet, "objectAtIndex:", {1}) == orderedBeta &&
                invoke(orderedSet, "objectAtIndex:", {2}) == orderedGamma,
            "NSOrderedSet factory preserves insertion order");
    require(invoke(orderedSet, "firstObject") == orderedAlpha &&
                invoke(orderedSet, "lastObject") == orderedGamma,
            "NSOrderedSet firstObject/lastObject match stored order");
    require(invoke(orderedSet, "containsObject:", {hostString("beta")}) == 1 &&
                invoke(orderedSet, "containsObject:", {hostString("omega")}) == 0,
            "NSOrderedSet membership compares host string values");

    const uint64_t mutableOrderedSet = invoke(
        nsMutableOrderedSetClass, "orderedSetWithObject:", {orderedAlpha});
    require(mutableOrderedSet != 0,
            "NSMutableOrderedSet factory returns an object");
    invoke(mutableOrderedSet, "addObject:", {orderedBeta});
    invoke(mutableOrderedSet, "addObject:", {orderedGamma});
    invoke(mutableOrderedSet, "addObject:", {orderedBeta});
    require(invoke(mutableOrderedSet, "count") == 3,
            "NSMutableOrderedSet addObject deduplicates identical members");
    require(invoke(mutableOrderedSet, "objectAtIndex:", {0}) == orderedAlpha &&
                invoke(mutableOrderedSet, "objectAtIndex:", {1}) == orderedBeta &&
                invoke(mutableOrderedSet, "objectAtIndex:", {2}) == orderedGamma,
            "NSMutableOrderedSet addObject preserves insertion order");
    invoke(mutableOrderedSet, "removeObject:", {hostString("beta")});
    require(invoke(mutableOrderedSet, "count") == 2 &&
                invoke(mutableOrderedSet, "objectAtIndex:", {0}) == orderedAlpha &&
                invoke(mutableOrderedSet, "objectAtIndex:", {1}) == orderedGamma,
            "NSMutableOrderedSet removeObject compacts order by host value");

    const uint64_t orderedMutableCopy = invoke(orderedSet, "mutableCopy");
    require(orderedMutableCopy != 0 &&
                invoke(orderedMutableCopy, "count") == 3 &&
                invoke(orderedMutableCopy, "objectAtIndex:", {0}) == orderedAlpha &&
                invoke(orderedMutableCopy, "objectAtIndex:", {2}) == orderedGamma,
            "NSOrderedSet mutableCopy preserves count and order");
    objects.fill(0);
    objects[0] = orderedBeta;
    const uint64_t removedSource = invoke(
        nsArrayClass, "arrayWithObjects:count:", {objectsBase, 1});
    invoke(orderedMutableCopy, "removeObjectsInArray:", {removedSource});
    require(invoke(orderedMutableCopy, "count") == 2 &&
                invoke(orderedMutableCopy, "objectAtIndex:", {0}) == orderedAlpha &&
                invoke(orderedMutableCopy, "objectAtIndex:", {1}) == orderedGamma,
            "NSMutableOrderedSet removeObjectsInArray: removes matching objects in order");
    const uint64_t orderedSetView = invoke(orderedSet, "set");
    require(orderedSetView != 0 && invoke(orderedSetView, "count") == 3 &&
                invoke(orderedSetView, "containsObject:", {orderedBeta}) == 1,
            "NSOrderedSet set returns an NSSet containing its members");
    const uint64_t classSet = invoke(nsMutableOrderedSetClass, "orderedSet");
    invoke(classSet, "addObject:", {nsMutableStringClass});
    require(invoke(classSet, "containsObject:", {nsMutableStringClass}) == 1 &&
                invoke(classSet, "containsObject:", {nsMutableArrayClass}) == 0,
            "NSSet membership distinguishes distinct class objects");

    // NSIndexSet / NSMutableIndexSet: factories, add, contains, first, last.
    const uint64_t immutableIndexSet = invoke(
        nsIndexSetClass, "indexSetWithIndexesInRange:", {2, 3});
    require(immutableIndexSet != 0,
            "NSIndexSet range factory returns an object");
    require(invoke(immutableIndexSet, "count") == 3 &&
                invoke(immutableIndexSet, "containsIndex:", {2}) == 1 &&
                invoke(immutableIndexSet, "containsIndex:", {4}) == 1 &&
                invoke(immutableIndexSet, "containsIndex:", {1}) == 0 &&
                invoke(immutableIndexSet, "containsIndex:", {5}) == 0,
            "NSIndexSet range factory contains exactly the requested range");
    require(invoke(immutableIndexSet, "firstIndex") == 2 &&
                invoke(immutableIndexSet, "lastIndex") == 4,
            "NSIndexSet range factory exposes first/last indexes");

    uint64_t mutableIndexSet = 0;
    require(runtime::allocateWin32FoundationObject(
                nsMutableIndexSetClass, mutableIndexSet) &&
                mutableIndexSet != 0,
            "NSMutableIndexSet allocation succeeds");
    invoke(mutableIndexSet, "addIndex:", {7});
    invoke(mutableIndexSet, "addIndex:", {3});
    invoke(mutableIndexSet, "addIndex:", {7});
    require(invoke(mutableIndexSet, "count") == 2 &&
                invoke(mutableIndexSet, "containsIndex:", {3}) == 1 &&
                invoke(mutableIndexSet, "containsIndex:", {7}) == 1 &&
                invoke(mutableIndexSet, "firstIndex") == 3 &&
                invoke(mutableIndexSet, "lastIndex") == 7,
            "NSMutableIndexSet addIndex sorts and deduplicates indexes");
    invoke(mutableIndexSet, "removeIndex:", {3});
    require(invoke(mutableIndexSet, "containsIndex:", {3}) == 0 &&
                invoke(mutableIndexSet, "firstIndex") == 7 &&
                invoke(mutableIndexSet, "lastIndex") == 7,
            "NSMutableIndexSet removeIndex updates first/last indexes");

    uint64_t emptyIndexSet = 0;
    require(runtime::allocateWin32FoundationObject(
                nsIndexSetClass, emptyIndexSet) &&
                emptyIndexSet != 0,
            "NSIndexSet allocation succeeds");
    constexpr uint64_t kDarwinNSNotFound = 0x7fffffffffffffffULL;
    require(invoke(emptyIndexSet, "firstIndex") == kDarwinNSNotFound &&
                invoke(emptyIndexSet, "lastIndex") == kDarwinNSNotFound,
            "empty NSIndexSet reports NSNotFound (NSIntegerMax) endpoints");

    // NSString: compare, case-insensitive compare, appendString, appendFormat.
    const uint64_t stringApple = hostString("apple");
    const uint64_t stringBanana = hostString("banana");
    require(invoke(stringApple, "compare:", {hostString("apple")}) == 0,
            "NSString compare: reports equal host strings as equal");
    require(static_cast<int64_t>(invoke(stringApple, "compare:", {stringBanana})) < 0 &&
                static_cast<int64_t>(invoke(stringBanana, "compare:", {stringApple})) > 0,
            "NSString compare: orders host strings lexicographically");

    const uint64_t stringMixed = hostString("Hello");
    const uint64_t stringLower = hostString("hello");
    require(static_cast<int64_t>(invoke(stringMixed, "compare:", {stringLower})) != 0,
            "NSString compare: remains case-sensitive");
    require(invoke(stringMixed, "caseInsensitiveCompare:", {stringLower}) == 0,
            "NSString caseInsensitiveCompare: ignores ASCII case");
    require(invoke(stringMixed, "compare:options:", {stringLower, 1}) == 0,
            "NSString compare:options: honors NSCaseInsensitiveSearch");
    require(invoke(hostString("zzHELLOzz"), "compare:options:range:",
                   {stringLower, 1, 2, 5}) == 0,
            "NSString compare:options:range: compares only the requested range");

    const uint64_t missingRangeString = hostString("abc");
    require(invoke(missingRangeString, "rangeOfString:", {hostString("z")}) ==
                    kDarwinNSNotFound &&
                frame.generalPurpose[1] == 0,
            "NSString rangeOfString: reports Darwin NSNotFound location/length");
    const uint64_t nsCharacterSetClass = resolveClass("NSCharacterSet");
    const uint64_t digitSet =
        invoke(nsCharacterSetClass, "decimalDigitCharacterSet");
    require(digitSet != 0 &&
                invoke(missingRangeString, "rangeOfCharacterFromSet:",
                       {digitSet}) == kDarwinNSNotFound &&
                frame.generalPurpose[1] == 0,
            "NSString rangeOfCharacterFromSet: reports Darwin NSNotFound");
    require(invoke(hostString("a1c"), "rangeOfCharacterFromSet:",
                   {digitSet}) == 1 &&
                frame.generalPurpose[1] == 1,
            "NSString rangeOfCharacterFromSet: reports found character range");

    const uint64_t mutableString = invoke(nsMutableStringClass, "string");
    require(mutableString != 0,
            "NSMutableString factory returns a host string object");
    invoke(mutableString, "appendString:", {hostString("hello")});
    require(stringText(mutableString) == "hello",
            "NSMutableString appendString: appends host string content");
    stack[0] = hostString("world");
    stack[1] = 42;
    invoke(mutableString, "appendFormat:", {hostString("%@-%d")}, stackBase);
    require(stringText(mutableString) == "helloworld-42",
            "NSMutableString appendFormat: formats host stack arguments");

    // NSArray: componentsJoinedByString and sortUsingSelector with host strings.
    const uint64_t joinBeta = hostString("beta");
    const uint64_t joinAlpha = hostString("alpha");
    const uint64_t joinGamma = hostString("gamma");
    objects.fill(0);
    objects[0] = joinBeta;
    objects[1] = joinAlpha;
    objects[2] = joinGamma;
    const uint64_t joinArray = invoke(
        nsArrayClass, "arrayWithObjects:count:", {objectsBase, 3});
    require(joinArray != 0, "NSArray factory returns an object");
    const uint64_t joined = invoke(
        joinArray, "componentsJoinedByString:", {hostString(",")});
    require(joined != 0 && stringText(joined) == "beta,alpha,gamma",
            "NSArray componentsJoinedByString: joins host strings in order");

    const uint64_t sortableArray = invoke(nsMutableArrayClass, "array");
    require(sortableArray != 0, "NSMutableArray factory returns an object");
    invoke(sortableArray, "addObject:", {joinBeta});
    invoke(sortableArray, "addObject:", {joinAlpha});
    invoke(sortableArray, "addObject:", {joinGamma});
    invoke(sortableArray, "sortUsingSelector:", {objc::internSelector("compare:")});
    require(invoke(sortableArray, "count") == 3 &&
                invoke(sortableArray, "objectAtIndex:", {0}) == joinAlpha &&
                invoke(sortableArray, "objectAtIndex:", {1}) == joinBeta &&
                invoke(sortableArray, "objectAtIndex:", {2}) == joinGamma,
            "NSArray sortUsingSelector: sorts host strings with compare:");
    const uint64_t sortedJoined = invoke(
        sortableArray, "componentsJoinedByString:", {hostString(",")});
    require(sortedJoined != 0 && stringText(sortedJoined) == "alpha,beta,gamma",
            "NSArray sortUsingSelector: preserves sorted content");

    // NSDictionary: subscript setter and removeObjectsForKeys.
    const uint64_t mutableDictionary = invoke(nsMutableDictionaryClass, "dictionary");
    require(mutableDictionary != 0,
            "NSMutableDictionary factory returns an object");
    const uint64_t dictKeyOne = hostString("one");
    const uint64_t dictKeyTwo = hostString("two");
    const uint64_t dictKeyThree = hostString("three");
    const uint64_t dictValueOne = hostString("value-one");
    const uint64_t dictValueTwo = hostString("value-two");
    const uint64_t dictValueThree = hostString("value-three");
    invoke(mutableDictionary, "setObject:forKeyedSubscript:",
           {dictValueOne, dictKeyOne});
    invoke(mutableDictionary, "setObject:forKeyedSubscript:",
           {dictValueTwo, dictKeyTwo});
    invoke(mutableDictionary, "setObject:forKeyedSubscript:",
           {dictValueThree, dictKeyThree});
    require(invoke(mutableDictionary, "count") == 3 &&
                invoke(mutableDictionary, "objectForKeyedSubscript:", {dictKeyOne}) ==
                    dictValueOne &&
                invoke(mutableDictionary, "objectForKeyedSubscript:", {dictKeyTwo}) ==
                    dictValueTwo &&
                invoke(mutableDictionary, "objectForKeyedSubscript:", {dictKeyThree}) ==
                    dictValueThree,
            "NSDictionary setObject:forKeyedSubscript: stores values by host string key");
    objects.fill(0);
    objects[0] = dictKeyOne;
    objects[1] = dictKeyThree;
    const uint64_t removalKeys = invoke(
        nsArrayClass, "arrayWithObjects:count:", {objectsBase, 2});
    invoke(mutableDictionary, "removeObjectsForKeys:", {removalKeys});
    require(invoke(mutableDictionary, "count") == 1 &&
                invoke(mutableDictionary, "objectForKeyedSubscript:", {dictKeyOne}) == 0 &&
                invoke(mutableDictionary, "objectForKeyedSubscript:", {dictKeyTwo}) ==
                    dictValueTwo &&
                invoke(mutableDictionary, "objectForKeyedSubscript:", {dictKeyThree}) == 0,
            "NSDictionary removeObjectsForKeys: removes every requested key");
    const uint64_t fileTypeValue = hostString("NSFileTypeRegular");
    invoke(mutableDictionary, "setObject:forKeyedSubscript:",
           {fileTypeValue, hostString("NSFileType")});
    require(invoke(mutableDictionary, "fileType") == fileTypeValue,
            "NSDictionary fileType exposes the NSFileType attribute value");
    const uint64_t plistText = hostString(
        "{\n  key = \"value\";\n  // comment\n  list = (one, two);\n}");
    const uint64_t parsedPlist = invoke(plistText, "propertyList");
    require(parsedPlist != 0 &&
                stringText(invoke(parsedPlist, "objectForKey:",
                                  {hostString("key")})) == "value" &&
                invoke(invoke(parsedPlist, "objectForKey:",
                              {hostString("list")}), "count") == 2,
            "NSString propertyList parses OpenStep ASCII property lists");

    // NSBundle: application context, path selectors, allBundles.
    const auto tempRoot = std::filesystem::temp_directory_path();
    auto darwinHostPath = [](const std::filesystem::path& path) {
        std::string text = path.generic_string();
        if (!text.empty() && text.front() != '/') text.insert(text.begin(), '/');
        return text;
    };
    const std::string bundlePath = darwinHostPath(
        tempRoot / "mosaic-win32-foundation-runtime-contract-8f3c2a1b-missing.app");
    const std::string executablePath =
        bundlePath + "/Contents/MacOS/MosaicFoundationContract";
    const std::string extraBundlePath = darwinHostPath(
        tempRoot / "mosaic-win32-foundation-runtime-contract-8f3c2a1b-extra.framework");
    runtime::win32FoundationSetApplicationContext(
        bundlePath, executablePath, "org.mosaic.foundation.contract");
    const uint64_t mainBundle = invoke(nsBundleClass, "mainBundle");
    require(mainBundle != 0, "NSBundle mainBundle returns an object");
    require(stringText(invoke(mainBundle, "bundlePath")) == bundlePath,
            "NSBundle bundlePath reflects the configured bundle path");
    require(stringText(invoke(mainBundle, "executablePath")) == executablePath,
            "NSBundle executablePath reflects the configured executable path");
    require(stringText(invoke(mainBundle, "bundleIdentifier")) ==
                "org.mosaic.foundation.contract",
            "NSBundle bundleIdentifier reflects the configured identifier");
    require(stringText(invoke(mainBundle, "resourcePath")) == bundlePath + "/Resources",
            "NSBundle resourcePath resolves the fallback Resources directory");
    require(stringText(invoke(mainBundle, "builtInPlugInsPath")) ==
                bundlePath + "/Contents/PlugIns",
            "NSBundle builtInPlugInsPath uses Contents/PlugIns");
    require(stringText(invoke(mainBundle, "privateFrameworksPath")) ==
                bundlePath + "/Contents/Frameworks",
            "NSBundle privateFrameworksPath uses Contents/Frameworks");
    require(stringText(invoke(mainBundle, "sharedSupportPath")) ==
                bundlePath + "/Contents/SharedSupport",
            "NSBundle sharedSupportPath uses Contents/SharedSupport");
    const uint64_t resourceURL = invoke(mainBundle, "resourceURL");
    require(resourceURL != 0 &&
                stringText(invoke(resourceURL, "path")) == bundlePath + "/Resources",
            "NSBundle resourceURL returns the resource directory path");

    const uint64_t extraBundle = invoke(
        nsBundleClass, "bundleWithPath:", {hostString(extraBundlePath)});
    require(extraBundle != 0, "NSBundle bundleWithPath: returns an object");
    require(stringText(invoke(extraBundle, "bundlePath")) == extraBundlePath,
            "NSBundle bundleWithPath: preserves the normalized path");
    const uint64_t allBundles = invoke(nsBundleClass, "allBundles");
    require(allBundles != 0, "NSBundle allBundles returns an array");
    require(invoke(allBundles, "count") == 2 &&
                invoke(allBundles, "firstObject") == mainBundle,
            "NSBundle allBundles exposes the main bundle first");
    require(invoke(allBundles, "containsObject:", {mainBundle}) == 1 &&
                invoke(allBundles, "containsObject:", {extraBundle}) == 1,
            "NSBundle allBundles includes main and registered bundles");

    const auto frameworkPath =
        tempRoot / "mosaic-win32-foundation-runtime-contract-8f3c2a1b-sample.framework";
    std::error_code frameworkError;
    std::filesystem::remove_all(frameworkPath, frameworkError);
    std::filesystem::create_directories(
        frameworkPath / "Versions" / "A" / "Resources", frameworkError);
    require(!frameworkError, "temporary framework layout creates");
    {
        std::ofstream probe(frameworkPath / "Versions" / "A" / "Resources" /
                                "Probe.txt",
                            std::ios::binary);
        probe << "probe";
        const std::filesystem::path executableFile =
            frameworkPath / "Versions" / "A" /
            "mosaic-win32-foundation-runtime-contract-8f3c2a1b-sample";
        std::ofstream executable(executableFile, std::ios::binary);
        executable << "binary";
    }
    const uint64_t frameworkBundle = invoke(
        nsBundleClass, "bundleWithPath:",
        {hostString(darwinHostPath(frameworkPath))});
    const uint64_t frameworkProbe = invoke(
        frameworkBundle, "pathForResource:ofType:",
        {hostString("Probe"), hostString("txt")});
    require(frameworkProbe != 0 &&
                stringText(frameworkProbe).ends_with(
                    "/Versions/A/Resources/Probe.txt"),
            "NSBundle framework resource lookup resolves Versions/*/Resources");
    const uint64_t frameworkExecutable =
        invoke(frameworkBundle, "executablePath");
    require(frameworkExecutable != 0 &&
                stringText(frameworkExecutable).ends_with(
                    "/Versions/A/mosaic-win32-foundation-runtime-contract-8f3c2a1b-sample"),
            "NSBundle framework executablePath resolves Versions/A binary");
    const uint64_t frameworkResources = invoke(
        frameworkBundle, "pathsForResourcesOfType:inDirectory:",
        {hostString("txt"), 0});
    require(frameworkResources != 0 &&
                invoke(frameworkResources, "count") == 1,
            "NSBundle pathsForResourcesOfType:inDirectory: enumerates resources");
    const uint64_t frameworkFileManager =
        invoke(nsFileManagerClass, "defaultManager");
    const std::string frameworkGuestPath = darwinHostPath(frameworkPath);
    require(invoke(frameworkFileManager, "fileExistsAtPath:",
                   {hostString(frameworkGuestPath + "/Resources/Probe.txt")}) == 1 &&
                invoke(frameworkFileManager, "fileExistsAtPath:",
                       {hostString(frameworkGuestPath +
                                   "/mosaic-win32-foundation-runtime-contract-8f3c2a1b-sample")}) == 1,
            "broken framework root symlink paths resolve to Versions/A content");
    const std::filesystem::path dictionaryPlistPath =
        tempRoot /
        "mosaic-win32-foundation-runtime-contract-8f3c2a1b-dictionary.plist";
    {
        std::ofstream plist(dictionaryPlistPath, std::ios::binary);
        plist << "{ answer = test; }\n";
    }
    const uint64_t dictionaryFromFile = invoke(
        nsMutableDictionaryClass, "dictionaryWithContentsOfFile:",
        {hostString(darwinHostPath(dictionaryPlistPath))});
    require(dictionaryFromFile != 0 &&
                stringText(invoke(dictionaryFromFile, "objectForKey:",
                                  {hostString("answer")})) == "test",
            "NSDictionary dictionaryWithContentsOfFile: parses OpenStep plists");
    std::filesystem::remove_all(frameworkPath, frameworkError);

    const auto textFilePath =
        tempRoot / "mosaic-win32-foundation-runtime-contract-8f3c2a1b-text.txt";
    {
        std::ofstream textFile(textFilePath, std::ios::binary);
        textFile << "alpha-beta";
    }
    objects[kErrorSlotIndex] = 0xdeadbeefULL;
    const uint64_t nsStringClass = resolveClass("NSString");
    const uint64_t loadedText = invoke(
        nsStringClass, "stringWithContentsOfFile:encoding:error:",
        {hostString(darwinHostPath(textFilePath)), 4, errorPointer});
    require(loadedText != 0 && stringText(loadedText) == "alpha-beta" &&
                objects[kErrorSlotIndex] == 0,
            "NSString stringWithContentsOfFile:encoding:error: reads UTF-8 files");
    std::error_code textFileError;
    std::filesystem::remove(textFilePath, textFileError);

    // NSData: write/read failures populate NSCocoaErrorDomain NSError out params.
    const uint64_t emptyData = invoke(nsDataClass, "data");
    require(emptyData != 0, "NSData factory returns a host data object");
    const std::string writeFailurePath = darwinHostPath(
        tempRoot /
        "mosaic-win32-foundation-runtime-contract-8f3c2a1b-missing-dir" /
        "out.bin");
    objects[kErrorSlotIndex] = 0;
    const uint64_t writeResult = invoke(
        emptyData, "writeToFile:options:error:",
        {hostString(writeFailurePath), 0, errorPointer});
    require(writeResult == 0,
            "NSData writeToFile:options:error: reports failure for a missing directory");
    const uint64_t writeErrorToken = objects[kErrorSlotIndex];
    require(writeErrorToken != 0,
            "NSData write failure populates the NSError out parameter");
    std::string writeErrorDomain;
    int64_t writeErrorCode = 0;
    uint64_t writeErrorUserInfo = 0;
    require(runtime::win32FoundationErrorInfo(
                writeErrorToken, writeErrorDomain, writeErrorCode,
                writeErrorUserInfo),
            "NSData write failure produces a host NSError object");
    require(writeErrorDomain == "NSCocoaErrorDomain" && writeErrorCode != 0,
            "NSData write failure populates an NSCocoaErrorDomain NSError");
    stack[0] = writeErrorToken;
    const uint64_t formattedError = invoke(
        nsMutableStringClass, "stringWithFormat:",
        {hostString("error=%@")}, stackBase);
    require(formattedError != 0 &&
                stringText(formattedError).find("NSCocoaErrorDomain") !=
                    std::string::npos,
            "NSString stringWithFormat: formats %@ using host NSError descriptions");

    const auto largeDataPath =
        tempRoot / "mosaic-win32-foundation-runtime-contract-8f3c2a1b-large.bin";
    {
        std::ofstream large(largeDataPath, std::ios::binary);
        const std::string chunk(1024 * 1024, 'x');
        for (int index = 0; index < 5; ++index) large.write(chunk.data(), chunk.size());
    }
    const uint64_t largeData = invoke(
        nsDataClass, "dataWithContentsOfFile:",
        {hostString(darwinHostPath(largeDataPath))});
    require(largeData != 0 &&
                invoke(largeData, "length") == 5U * 1024U * 1024U,
            "NSData dataWithContentsOfFile: handles files beyond the old 4 MiB arena");
    std::error_code largeDataError;
    std::filesystem::remove(largeDataPath, largeDataError);

    const std::string missingReadPath = darwinHostPath(
        tempRoot /
        "mosaic-win32-foundation-runtime-contract-8f3c2a1b-missing-file.bin");
    const uint64_t missingURL = invoke(
        nsURLClass, "fileURLWithPath:", {hostString(missingReadPath)});
    require(missingURL != 0, "NSURL fileURLWithPath: returns a URL object");
    const uint64_t readTarget = invoke(nsDataClass, "data");
    require(readTarget != 0, "NSData target allocation succeeds");
    objects[kErrorSlotIndex] = 0;
    const uint64_t readResult = invoke(
        readTarget, "initWithContentsOfURL:options:error:",
        {missingURL, 0, errorPointer});
    require(readResult == 0,
            "NSData initWithContentsOfURL:options:error: returns nil for a missing URL");
    const uint64_t readErrorToken = objects[kErrorSlotIndex];
    require(readErrorToken != 0,
            "NSData read failure populates the NSError out parameter");
    std::string readErrorDomain;
    int64_t readErrorCode = 0;
    uint64_t readErrorUserInfo = 0;
    require(runtime::win32FoundationErrorInfo(
                readErrorToken, readErrorDomain, readErrorCode, readErrorUserInfo),
            "NSData read failure produces a host NSError object");
    require(readErrorDomain == "NSCocoaErrorDomain" && readErrorCode != 0,
            "NSData read failure populates an NSCocoaErrorDomain NSError");
    const auto* errorFields = reinterpret_cast<const uint64_t*>(readErrorToken);
    require(errorFields[2] == static_cast<uint64_t>(readErrorCode) &&
                errorFields[3] != 0 && errorFields[4] == readErrorUserInfo,
            "NSError exposes code/domain/userInfo at the Swift-compatible field offsets");
    require(stringText(errorFields[3]) == "NSCocoaErrorDomain",
            "NSError field domain token resolves to the domain string");

    const uint64_t missingPlistURL = invoke(
        nsURLClass, "fileURLWithPath:", {hostString(missingReadPath)});
    objects[kErrorSlotIndex] = 0;
    const uint64_t missingDictionary = invoke(
        nsMutableDictionaryClass, "dictionaryWithContentsOfURL:error:",
        {missingPlistURL, errorPointer});
    require(missingDictionary == 0, "missing plist dictionary lookup returns nil");
    const uint64_t missingDictionaryError = objects[kErrorSlotIndex];
    require(missingDictionaryError != 0,
            "missing plist dictionary lookup populates the NSError out parameter");
    std::string plistErrorDomain;
    int64_t plistErrorCode = 0;
    uint64_t plistErrorUserInfo = 0;
    require(runtime::win32FoundationErrorInfo(
                missingDictionaryError, plistErrorDomain, plistErrorCode,
                plistErrorUserInfo) &&
                plistErrorDomain == "NSCocoaErrorDomain" && plistErrorCode == 260,
            "missing plist dictionary reports NSFileReadNoSuchFileError");

    // NSNotification / NSNotificationCenter: factory, getters, observers.
    runtime::win32FoundationSetGuestFunctionCallback(
        [](uint64_t, const std::array<uint64_t, 8>&, size_t,
           uint64_t& result) {
            result = 0;
            return mosaic::core::Status::ok();
        });
    const uint64_t notificationName =
        hostString("org.mosaic.foundation.notification");
    const uint64_t notificationSender = hostString("notification-sender");
    const uint64_t notificationUserInfo =
        invoke(nsMutableDictionaryClass, "dictionary");
    require(notificationUserInfo != 0,
            "NSNotification userInfo dictionary allocation succeeds");
    const uint64_t notificationInfoKey = hostString("payload");
    const uint64_t notificationInfoValue = hostString("value");
    invoke(notificationUserInfo, "setObject:forKeyedSubscript:",
           {notificationInfoValue, notificationInfoKey});
    const uint64_t notification = invoke(
        nsNotificationClass, "notificationWithName:object:userInfo:",
        {notificationName, notificationSender, notificationUserInfo});
    require(notification != 0,
            "NSNotification notificationWithName:object:userInfo: returns an object");
    const uint64_t notificationNameOut = invoke(notification, "name");
    require(notificationNameOut != 0 &&
                stringText(notificationNameOut) ==
                    "org.mosaic.foundation.notification",
            "NSNotification name getter preserves the notification name");
    require(invoke(notification, "object") == notificationSender,
            "NSNotification object getter preserves the object token");
    require(invoke(notification, "userInfo") == notificationUserInfo,
            "NSNotification userInfo getter preserves the dictionary token");

    const uint64_t notificationWithoutInfo = invoke(
        nsNotificationClass, "notificationWithName:object:",
        {notificationName, notificationSender});
    require(notificationWithoutInfo != 0 &&
                invoke(notificationWithoutInfo, "userInfo") == 0,
            "NSNotification notificationWithName:object: defaults userInfo to nil");

    const uint64_t notificationCenter =
        invoke(nsNotificationCenterClass, "defaultCenter");
    require(notificationCenter != 0 &&
                invoke(nsNotificationCenterClass, "defaultCenter") ==
                    notificationCenter,
            "NSNotificationCenter defaultCenter returns a stable singleton");
    const uint64_t notificationObserver = hostString("test-observer-token");
    const uint64_t notificationSelector =
        objc::internSelector("mosaicNotificationObserver:");
    invoke(notificationCenter, "addObserver:selector:name:object:",
           {notificationObserver, notificationSelector, notificationName, 0});
    require(invoke(notificationCenter, "postNotificationName:object:",
                   {notificationName, notificationSender}) == 0,
            "NSNotificationCenter postNotificationName:object: with an observer is safe");
    require(invoke(notificationCenter, "postNotification:", {notification}) == 0,
            "NSNotificationCenter postNotification: with an observer is safe");

    const uint64_t blockNotificationName =
        hostString("org.mosaic.foundation.block-notification");
    const uint64_t blockObserver = invoke(
        notificationCenter, "addObserverForName:object:queue:usingBlock:",
        {blockNotificationName, 0, 0, hostString("test-block-token")});
    require(blockObserver != 0,
            "NSNotificationCenter addObserverForName:object:queue:usingBlock: stores a block token");
    invoke(notificationCenter, "removeObserver:", {blockObserver});
    invoke(notificationCenter, "postNotificationName:object:",
           {blockNotificationName, 0});
    invoke(notificationCenter, "removeObserver:", {notificationObserver});

    // NSDate date arithmetic and fixed reference dates.
    const uint64_t contractReferenceDate = invokeWithVector(
        nsDateClass, "dateWithTimeIntervalSinceReferenceDate:", {0.0});
    require(contractReferenceDate != 0,
            "NSDate dateWithTimeIntervalSinceReferenceDate: returns an object");
    const uint64_t addedDate = invokeWithVector(
        contractReferenceDate, "dateByAddingTimeInterval:", {42.5});
    require(addedDate != 0 && addedDate != contractReferenceDate,
            "NSDate dateByAddingTimeInterval: returns a new date");
    invoke(addedDate, "timeIntervalSinceDate:", {contractReferenceDate});
    require(std::abs(getVectorDouble(frame, 0) - 42.5) < 1e-9,
            "NSDate dateByAddingTimeInterval: preserves the added interval");
    invoke(addedDate, "timeIntervalSinceReferenceDate");
    require(std::abs(getVectorDouble(frame, 0) - 42.5) < 1e-9,
            "NSDate timeIntervalSinceReferenceDate reflects the reference epoch");
    require(static_cast<int64_t>(invoke(
                addedDate, "compare:", {contractReferenceDate})) > 0 &&
                static_cast<int64_t>(invoke(
                    contractReferenceDate, "compare:", {addedDate})) < 0,
            "NSDate compare: orders dates chronologically");
    const uint64_t secondReferenceDate = invokeWithVector(
        nsDateClass, "dateWithTimeIntervalSinceReferenceDate:", {0.0});
    require(invoke(contractReferenceDate, "isEqualToDate:",
                   {secondReferenceDate}) == 1,
            "NSDate isEqualToDate: matches identical reference dates");

    // NSDateFormatter: fixed format, UTC output, round-trip parsing.
    uint64_t dateFormatter = 0;
    require(runtime::allocateWin32FoundationObject(
                nsDateFormatterClass, dateFormatter) &&
                dateFormatter != 0,
            "NSDateFormatter allocation succeeds");
    const uint64_t dateFormatString = hostString("yyyy-MM-dd HH:mm:ss");
    invoke(dateFormatter, "setDateFormat:", {dateFormatString});
    const uint64_t dateFormatOut = invoke(dateFormatter, "dateFormat");
    require(dateFormatOut != 0 &&
                stringText(dateFormatOut) == "yyyy-MM-dd HH:mm:ss",
            "NSDateFormatter dateFormat/setDateFormat: round-trips the pattern");
    const uint64_t formattedDate =
        invoke(dateFormatter, "stringFromDate:", {contractReferenceDate});
    require(formattedDate != 0 &&
                stringText(formattedDate) == "2001-01-01 00:00:00",
            "NSDateFormatter stringFromDate: formats the 2001 reference date in UTC");
    const uint64_t parsedDate =
        invoke(dateFormatter, "dateFromString:", {formattedDate});
    require(parsedDate != 0, "NSDateFormatter dateFromString: parses formatted dates");
    invoke(parsedDate, "timeIntervalSinceDate:", {contractReferenceDate});
    require(std::abs(getVectorDouble(frame, 0)) < 1e-6,
            "NSDateFormatter dateFromString: round-trips to the original date");

    // NSLocale: singleton, identifiers, and component dictionaries.
    const uint64_t currentLocale = invoke(nsLocaleClass, "currentLocale");
    require(currentLocale != 0 &&
                invoke(nsLocaleClass, "currentLocale") == currentLocale,
            "NSLocale currentLocale returns a stable singleton");
    const uint64_t currentLocaleIdentifier =
        invoke(currentLocale, "localeIdentifier");
    require(currentLocaleIdentifier != 0 &&
                !stringText(currentLocaleIdentifier).empty(),
            "NSLocale localeIdentifier returns a non-empty identifier");
    const uint64_t frenchLocale = invoke(
        nsLocaleClass, "localeWithLocaleIdentifier:", {hostString("fr-FR")});
    require(frenchLocale != 0 &&
                stringText(invoke(frenchLocale, "localeIdentifier")) == "fr_FR",
            "NSLocale localeWithLocaleIdentifier: normalizes locale identifiers");
    const uint64_t localeComponents = invoke(
        nsLocaleClass, "componentsFromLocaleIdentifier:", {hostString("en-US")});
    require(localeComponents != 0,
            "NSLocale componentsFromLocaleIdentifier: returns a dictionary");
    const uint64_t localeLanguage = invoke(
        localeComponents, "objectForKeyedSubscript:",
        {hostString("NSLocaleLanguageCode")});
    const uint64_t localeCountry = invoke(
        localeComponents, "objectForKeyedSubscript:",
        {hostString("NSLocaleCountryCode")});
    require(localeLanguage != 0 && stringText(localeLanguage) == "en" &&
                localeCountry != 0 && stringText(localeCountry) == "US",
            "NSLocale componentsFromLocaleIdentifier: exposes language and country components");

    // NSRunLoop / NSTimer: singletons, timer state, runMode:beforeDate:.
    const uint64_t currentRunLoop =
        invoke(nsRunLoopClass, "currentRunLoop");
    require(currentRunLoop != 0 &&
                invoke(nsRunLoopClass, "currentRunLoop") == currentRunLoop,
            "NSRunLoop currentRunLoop returns a stable singleton");
    const uint64_t mainRunLoop = invoke(nsRunLoopClass, "mainRunLoop");
    require(mainRunLoop != 0 &&
                invoke(nsRunLoopClass, "mainRunLoop") == mainRunLoop,
            "NSRunLoop mainRunLoop returns a stable singleton");
    require(mainRunLoop == currentRunLoop,
            "NSRunLoop currentRunLoop matches mainRunLoop on the main thread");
    const uint64_t timerUserInfo = hostString("timer-user-info");
    const uint64_t timer = invokeWithVector(
        nsTimerClass,
        "timerWithTimeInterval:target:selector:userInfo:repeats:",
        {60.0},
        {notificationObserver, objc::internSelector("mosaicTimerFired:"),
         timerUserInfo, 0});
    require(timer != 0,
            "NSTimer timerWithTimeInterval:target:selector:userInfo:repeats: returns an object");
    require(invoke(timer, "isValid") == 1,
            "NSTimer starts valid");
    invoke(timer, "timeInterval");
    require(std::abs(getVectorDouble(frame, 0) - 60.0) < 1e-9,
            "NSTimer timeInterval returns the requested interval");
    require(invoke(timer, "userInfo") == timerUserInfo,
            "NSTimer userInfo preserves the caller token");
    invoke(currentRunLoop, "addTimer:forMode:",
           {timer, hostString("kCFRunLoopDefaultMode")});
    const uint64_t runModeResult = invoke(
        currentRunLoop, "runMode:beforeDate:",
        {hostString("kCFRunLoopDefaultMode"), contractReferenceDate});
    require(runModeResult == 0 || runModeResult == 1,
            "NSRunLoop runMode:beforeDate: returns immediately");
    invoke(timer, "invalidate");
    require(invoke(timer, "isValid") == 0,
            "NSTimer invalidate clears timer validity");

    const uint64_t blockTimer = invokeWithVector(
        nsTimerClass, "scheduledTimerWithTimeInterval:repeats:block:",
        {0.25}, {1, hostString("timer-block-token")});
    require(blockTimer != 0,
            "NSTimer scheduledTimerWithTimeInterval:repeats:block: returns an object");
    require(invoke(blockTimer, "isValid") == 1,
            "scheduled timer starts valid");
    invoke(blockTimer, "invalidate");
    require(invoke(blockTimer, "isValid") == 0,
            "scheduled timer invalidate clears timer validity");

    // NSUserDefaults: values, URLs, representations, and persistent domains.
    const uint64_t userDefaults =
        invoke(nsUserDefaultsClass, "standardUserDefaults");
    require(userDefaults != 0 &&
                invoke(nsUserDefaultsClass, "standardUserDefaults") ==
                    userDefaults,
            "NSUserDefaults standardUserDefaults returns a stable singleton");
    const uint64_t defaultsKey = hostString("MosaicContract.value");
    const uint64_t defaultsValue = hostString("default-value");
    invoke(userDefaults, "setValue:forKey:", {defaultsValue, defaultsKey});
    require(invoke(userDefaults, "valueForKey:", {defaultsKey}) == defaultsValue,
            "NSUserDefaults setValue:forKey:/valueForKey: preserve object values");
    const uint64_t defaultsURLKey = hostString("MosaicContract.url");
    const uint64_t defaultsURL = invoke(
        nsURLClass, "fileURLWithPath:",
        {hostString(darwinHostPath(
            tempRoot /
            "mosaic-win32-foundation-runtime-contract-8f3c2a1b-url.txt"))});
    require(defaultsURL != 0, "NSUserDefaults URL fixture allocates");
    invoke(userDefaults, "setURL:forKey:", {defaultsURL, defaultsURLKey});
    const uint64_t loadedDefaultsURL =
        invoke(userDefaults, "URLForKey:", {defaultsURLKey});
    require(loadedDefaultsURL == defaultsURL,
            "NSUserDefaults setURL:forKey:/URLForKey: preserve URL objects");
    const uint64_t defaultsRepresentation =
        invoke(userDefaults, "dictionaryRepresentation");
    require(defaultsRepresentation != 0 &&
                invoke(defaultsRepresentation, "objectForKeyedSubscript:",
                       {defaultsKey}) == defaultsValue,
            "NSUserDefaults dictionaryRepresentation includes stored values");
    const uint64_t defaultsArrayKey = hostString("MosaicContract.stringArray");
    const uint64_t defaultsArrayElement = hostString("element");
    const uint64_t defaultsArray = invoke(
        nsArrayClass, "arrayWithObject:", {defaultsArrayElement});
    invoke(userDefaults, "setObject:forKey:",
           {defaultsArray, defaultsArrayKey});
    require(invoke(userDefaults, "stringArrayForKey:", {defaultsArrayKey}) ==
                defaultsArray &&
                invoke(userDefaults, "stringArrayForKey:", {defaultsKey}) == 0,
            "NSUserDefaults stringArrayForKey: returns stored arrays and nil otherwise");
    const uint64_t persistentDomainName =
        hostString("org.mosaic.foundation.contract.domain");
    const uint64_t persistentKey = hostString("MosaicContract.domainKey");
    const uint64_t persistentValue = hostString("domain-value");
    const uint64_t persistentSource =
        invoke(nsMutableDictionaryClass, "dictionary");
    invoke(persistentSource, "setObject:forKeyedSubscript:",
           {persistentValue, persistentKey});
    invoke(userDefaults, "setPersistentDomain:forName:",
           {persistentSource, persistentDomainName});
    const uint64_t persistedDomain = invoke(
        userDefaults, "persistentDomainForName:", {persistentDomainName});
    require(persistedDomain != 0 &&
                invoke(persistedDomain, "objectForKeyedSubscript:",
                       {persistentKey}) == persistentValue,
            "NSUserDefaults setPersistentDomain:forName:/persistentDomainForName: round-trip");
    invoke(userDefaults, "removePersistentDomainForName:",
           {persistentDomainName});
    require(invoke(userDefaults, "persistentDomainForName:",
                   {persistentDomainName}) == 0,
            "NSUserDefaults removePersistentDomainForName: removes the domain");

    // NSNull: singleton and equality/description contracts.
    const uint64_t nullToken = invoke(nsNullClass, "null");
    require(nullToken != 0 && invoke(nsNullClass, "null") == nullToken,
            "NSNull null returns a stable singleton");
    const uint64_t nullDescription = invoke(nullToken, "description");
    require(nullDescription != 0 && stringText(nullDescription) == "<null>",
            "NSNull description is <null>");
    require(invoke(nullToken, "isEqual:", {nullToken}) == 1 &&
                invoke(nullToken, "isEqual:", {hostString("not-null")}) == 0,
            "NSNull isEqual: only matches the null singleton");

    // NSValueTransformer: registry and identity transformation.
    uint64_t valueTransformer = 0;
    require(runtime::allocateWin32FoundationObject(
                nsValueTransformerClass, valueTransformer) &&
                valueTransformer != 0,
            "NSValueTransformer allocation succeeds");
    const uint64_t transformerName = hostString("MosaicContractTransformer");
    invoke(nsValueTransformerClass, "setValueTransformer:forName:",
           {valueTransformer, transformerName});
    require(invoke(nsValueTransformerClass, "valueTransformerForName:",
                   {transformerName}) == valueTransformer,
            "NSValueTransformer setValueTransformer:forName:/valueTransformerForName: round-trip");
    const uint64_t transformerInput = hostString("transformer-input");
    require(invoke(valueTransformer, "transformedValue:", {transformerInput}) ==
                transformerInput,
            "NSValueTransformer transformedValue: preserves the input token");

    // NSFileManager: subpaths, directory URLs, and URLForDirectory.
    const auto contractTreeRoot =
        tempRoot / "mosaic-win32-foundation-runtime-contract-8f3c2a1b-tree";
    std::error_code treeError;
    std::filesystem::remove_all(contractTreeRoot, treeError);
    treeError.clear();
    std::filesystem::create_directories(contractTreeRoot / "sub", treeError);
    require(!treeError, "temporary file-manager tree creates");
    {
        std::ofstream rootFile(contractTreeRoot / "root.txt",
                               std::ios::binary);
        rootFile << "root-data";
        std::ofstream childFile(contractTreeRoot / "sub" / "child.txt",
                                std::ios::binary);
        childFile << "child-data";
        std::ofstream handleFile(contractTreeRoot / "handle.txt",
                                 std::ios::binary);
        handleFile << "hello";
        std::ofstream writeFile(contractTreeRoot / "write.txt",
                                std::ios::binary);
        writeFile << "hello";
    }
    const std::string contractTreePath = darwinHostPath(contractTreeRoot);
    const uint64_t fileManager =
        invoke(nsFileManagerClass, "defaultManager");
    require(fileManager != 0 &&
                invoke(nsFileManagerClass, "defaultManager") == fileManager,
            "NSFileManager defaultManager returns a stable singleton");
    const uint64_t subpaths = invoke(
        fileManager, "subpathsAtPath:", {hostString(contractTreePath)});
    require(subpaths != 0 && invoke(subpaths, "count") == 5,
            "NSFileManager subpathsAtPath: returns all relative descendants");
    require(invoke(subpaths, "containsObject:", {hostString("root.txt")}) == 1 &&
                invoke(subpaths, "containsObject:",
                       {hostString("sub/child.txt")}) == 1 &&
                invoke(subpaths, "containsObject:",
                       {hostString("handle.txt")}) == 1,
            "NSFileManager subpathsAtPath: includes nested file paths");

    const uint64_t directoryURLs =
        invoke(fileManager, "URLsForDirectory:inDomains:", {5, 1});
    require(directoryURLs != 0 && invoke(directoryURLs, "count") >= 1,
            "NSFileManager URLsForDirectory:inDomains: returns URLs");
    const uint64_t firstDirectoryURL =
        invoke(directoryURLs, "firstObject");
    require(firstDirectoryURL != 0 &&
                !stringText(invoke(firstDirectoryURL, "path")).empty(),
            "NSFileManager URLsForDirectory:inDomains: URLs expose file paths");

    objects[kErrorSlotIndex] = 0xdeadbeefULL;
    const uint64_t cachesURL = invoke(
        fileManager,
        "URLForDirectory:inDomain:appropriateForURL:create:error:",
        {13, 1, 0, 0, errorPointer});
    require(cachesURL != 0 && objects[kErrorSlotIndex] == 0,
            "NSFileManager URLForDirectory:inDomain:appropriateForURL:create:error: returns a URL");
    require(stringText(invoke(cachesURL, "path")).ends_with("/Library/Caches"),
            "NSFileManager URLForDirectory resolves the Caches directory");
    objects[kErrorSlotIndex] = 0;
    const uint64_t invalidDirectoryURL = invoke(
        fileManager,
        "URLForDirectory:inDomain:appropriateForURL:create:error:",
        {13, 16, 0, 0, errorPointer});
    require(invalidDirectoryURL == 0 && objects[kErrorSlotIndex] != 0,
            "NSFileManager URLForDirectory reports an error for unsupported domains");

    // NSFileHandle: read, write, and close on a temporary file.
    const uint64_t handlePathToken =
        hostString(darwinHostPath(contractTreeRoot / "handle.txt"));
    const uint64_t readHandle = invoke(
        nsFileHandleClass, "fileHandleForReadingAtPath:", {handlePathToken});
    require(readHandle != 0,
            "NSFileHandle fileHandleForReadingAtPath: opens an existing file");
    const uint64_t readData = invoke(readHandle, "readDataToEndOfFile");
    require(readData != 0 && invoke(readData, "length") == 5,
            "NSFileHandle readDataToEndOfFile returns the file data");
    scratch.fill(0);
    invoke(readData, "getBytes:length:", {scratchBase, 5});
    require(std::string_view(reinterpret_cast<const char*>(scratch.data()), 5) ==
                "hello",
            "NSFileHandle readDataToEndOfFile preserves file contents");
    invoke(readHandle, "closeFile");

    const uint64_t writePathToken =
        hostString(darwinHostPath(contractTreeRoot / "write.txt"));
    const uint64_t writeHandle = invoke(
        nsFileHandleClass, "fileHandleForWritingAtPath:", {writePathToken});
    require(writeHandle != 0,
            "NSFileHandle fileHandleForWritingAtPath: opens an existing file");
    scratch.fill(0);
    std::memcpy(scratch.data(), "world", 5);
    const uint64_t writeData =
        invoke(nsDataClass, "dataWithBytes:length:", {scratchBase, 5});
    require(writeData != 0, "NSFileHandle write fixture data allocates");
    invoke(writeHandle, "writeData:", {writeData});
    invoke(writeHandle, "closeFile");
    std::ifstream writtenStream(contractTreeRoot / "write.txt", std::ios::binary);
    const std::string writtenContent(
        (std::istreambuf_iterator<char>(writtenStream)),
        std::istreambuf_iterator<char>());
    require(writtenContent == "world",
            "NSFileHandle writeData writes bytes to the temporary file");
    std::filesystem::remove_all(contractTreeRoot, treeError);

    // Pre-covered Foundation batch: NSPointerArray, NSUUID, JSON, predicates,
    // sort descriptors, date components/calendar, URL components, archiving.
    const uint64_t nsPointerArrayClass = resolveClass("NSPointerArray");
    const uint64_t pointerArray = invoke(
        nsPointerArrayClass, "strongObjectsPointerArray");
    require(pointerArray != 0 &&
                invoke(pointerArray, "count") == 0,
            "NSPointerArray strongObjectsPointerArray allocates an empty array");
    invoke(pointerArray, "addPointer:", {0x1234});
    invoke(pointerArray, "addPointer:", {0x5678});
    require(invoke(pointerArray, "count") == 2 &&
                invoke(pointerArray, "pointerAtIndex:", {0}) == 0x1234 &&
                invoke(pointerArray, "pointerAtIndex:", {1}) == 0x5678,
            "NSPointerArray addPointer:/pointerAtIndex: preserve raw pointers");
    invoke(pointerArray, "removePointerAtIndex:", {0});
    require(invoke(pointerArray, "count") == 1 &&
                invoke(pointerArray, "pointerAtIndex:", {0}) == 0x5678,
            "NSPointerArray removePointerAtIndex: compacts the array");

    const uint64_t nsUUIDClass = resolveClass("NSUUID");
    const uint64_t uuid = invoke(nsUUIDClass, "UUID");
    require(uuid != 0, "NSUUID UUID creates a UUID object");
    const uint64_t uuidString = invoke(uuid, "UUIDString");
    require(uuidString != 0 && stringText(uuidString).size() == 36,
            "NSUUID UUIDString returns the canonical 36-character form");
    uint64_t parsedUUID = 0;
    require(runtime::allocateWin32FoundationObject(nsUUIDClass, parsedUUID) &&
                parsedUUID != 0,
            "NSUUID allocation succeeds");
    const uint64_t fixedUUID = hostString("12345678-1234-5678-9ABC-DEF012345678");
    require(invoke(parsedUUID, "initWithUUIDString:", {fixedUUID}) == parsedUUID &&
                stringText(invoke(parsedUUID, "UUIDString")) ==
                    "12345678-1234-5678-9ABC-DEF012345678",
            "NSUUID initWithUUIDString:/UUIDString: round-trip");

    const uint64_t nsJSONClass = resolveClass("NSJSONSerialization");
    scratch.fill(0);
    const std::string_view jsonInput = "[1,\"two\"]";
    std::memcpy(scratch.data(), jsonInput.data(), jsonInput.size());
    const uint64_t jsonData = invoke(
        nsDataClass, "dataWithBytes:length:", {scratchBase, jsonInput.size()});
    objects[kErrorSlotIndex] = 0;
    const uint64_t jsonObject = invoke(
        nsJSONClass, "JSONObjectWithData:options:error:",
        {jsonData, 0, errorPointer});
    require(jsonObject != 0 && objects[kErrorSlotIndex] == 0 &&
                invoke(jsonObject, "count") == 2 &&
                stringText(invoke(jsonObject, "objectAtIndex:", {1})) == "two",
            "NSJSONSerialization parses JSON arrays into Foundation objects");
    const uint64_t serializedJSON = invoke(
        nsJSONClass, "dataWithJSONObject:options:error:",
        {jsonObject, 0, errorPointer});
    require(serializedJSON != 0 && invoke(serializedJSON, "length") > 0,
            "NSJSONSerialization dataWithJSONObject:options:error: serializes objects");

    const uint64_t nsPredicateClass = resolveClass("NSPredicate");
    const uint64_t predicateArg = hostString("needle");
    const uint64_t predicateArgs = invoke(
        nsArrayClass, "arrayWithObject:", {predicateArg});
    const uint64_t predicate = invoke(
        nsPredicateClass, "predicateWithFormat:argumentArray:",
        {hostString("SELF == %@"), predicateArgs});
    require(predicate != 0 &&
                invoke(predicate, "evaluateWithObject:", {hostString("needle")}) == 1 &&
                invoke(predicate, "evaluateWithObject:", {hostString("other")}) == 0,
            "NSPredicate predicateWithFormat:argumentArray:/evaluateWithObject: compare strings");

    const uint64_t nsSortDescriptorClass = resolveClass("NSSortDescriptor");
    const uint64_t descriptor = invoke(
        nsSortDescriptorClass, "sortDescriptorWithKey:ascending:",
        {hostString("name"), 1});
    require(descriptor != 0 &&
                stringText(invoke(descriptor, "key")) == "name" &&
                invoke(descriptor, "ascending") == 1,
            "NSSortDescriptor exposes key and ascending");

    const uint64_t nsDateComponentsClass = resolveClass("NSDateComponents");
    const uint64_t nsCalendarClass = resolveClass("NSCalendar");
    const uint64_t calendar = invoke(nsCalendarClass, "currentCalendar");
    require(calendar != 0, "NSCalendar currentCalendar returns a calendar");
    frame = {};
    frame.memory = memory;
    frame.generalPurpose[0] = nsDateClass;
    frame.generalPurpose[1] = objc::internSelector("dateWithTimeIntervalSince1970:");
    setVectorDouble(frame, 0, 1000000000.0);
    {
        bool handled = false;
        require(static_cast<bool>(runtime::dispatchWin32FoundationMessage(frame, handled)) &&
                    handled,
                "NSDate dateWithTimeIntervalSince1970: dispatch succeeds");
    }
    const uint64_t epochDate = frame.generalPurpose[0];
    const uint64_t components = invoke(
        calendar, "components:fromDate:",
        {0x04 | 0x08 | 0x10, epochDate});
    require(components != 0 &&
                invoke(components, "year") == 2001 &&
                invoke(components, "month") == 9 &&
                invoke(components, "day") == 9,
            "NSCalendar components:fromDate: converts a date into components");
    uint64_t allocatedComponents = 0;
    require(runtime::allocateWin32FoundationObject(
                nsDateComponentsClass, allocatedComponents) &&
                allocatedComponents != 0,
            "NSDateComponents allocation succeeds");
    invoke(allocatedComponents, "setYear:", {2024});
    invoke(allocatedComponents, "setMonth:", {2});
    invoke(allocatedComponents, "setDay:", {29});
    const uint64_t leapDate = invoke(calendar, "dateFromComponents:",
                                     {allocatedComponents});
    require(leapDate != 0, "NSCalendar dateFromComponents: creates a date");

    const uint64_t nsURLComponentsClass = resolveClass("NSURLComponents");
    const uint64_t componentsURL = invoke(
        nsURLComponentsClass, "componentsWithString:",
        {hostString("https://example.com:8443/a/b?x=1#frag")});
    require(componentsURL != 0 &&
                stringText(invoke(componentsURL, "scheme")) == "https" &&
                stringText(invoke(componentsURL, "host")) == "example.com" &&
                stringText(invoke(componentsURL, "path")) == "/a/b" &&
                stringText(invoke(componentsURL, "query")) == "x=1" &&
                stringText(invoke(componentsURL, "fragment")) == "frag",
            "NSURLComponents parses scheme/host/path/query/fragment");

    const uint64_t nsKeyedArchiverClass = resolveClass("NSKeyedArchiver");
    const uint64_t nsKeyedUnarchiverClass = resolveClass("NSKeyedUnarchiver");
    const uint64_t archiveRoot = hostString("archived-root");
    objects[kErrorSlotIndex] = 0;
    const uint64_t archiveData = invoke(
        nsKeyedArchiverClass,
        "archivedDataWithRootObject:requiringSecureCoding:error:",
        {archiveRoot, 0, errorPointer});
    require(archiveData != 0 && objects[kErrorSlotIndex] == 0,
            "NSKeyedArchiver archives a root object");
    const uint64_t unarchivedRoot = invoke(
        nsKeyedUnarchiverClass, "unarchivedObjectOfClass:fromData:error:",
        {nsDataClass, archiveData, errorPointer});
    require(unarchivedRoot == archiveRoot && objects[kErrorSlotIndex] == 0,
            "NSKeyedUnarchiver restores the archived root object");

    // NSProcessInfo: identity strings remain non-null.
    const uint64_t processInfo =
        invoke(nsProcessInfoClass, "processInfo");
    require(processInfo != 0 &&
                invoke(nsProcessInfoClass, "processInfo") == processInfo,
            "NSProcessInfo processInfo returns a stable singleton");
    const uint64_t processUserName = invoke(processInfo, "userName");
    const uint64_t processHomeDirectory = invoke(processInfo, "homeDirectory");
    const uint64_t processOperatingSystemName =
        invoke(processInfo, "operatingSystemName");
    require(processUserName != 0 && processHomeDirectory != 0 &&
                processOperatingSystemName != 0,
            "NSProcessInfo identity getters return non-null strings");
    require(!stringText(processUserName).empty() &&
                !stringText(processHomeDirectory).empty() &&
                !stringText(processOperatingSystemName).empty(),
            "NSProcessInfo identity strings are non-empty");

    std::cout << "Win32 Foundation runtime contracts passed\n";
    return 0;
}
