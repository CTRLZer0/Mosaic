// Mosaic — Foundation object runtime for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32FoundationRuntime.h"

#if defined(_WIN32)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <memory>
#include <random>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <mutex>
#include <new>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <mosaic/appkit/AppKitDrawing.h>
#include <mosaic/appkit/SceneGraphicsContext.h>
#include <mosaic/core/PropertyList.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/graphics/SoftwareSceneRenderer.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>
#include <mosaic/platform/Environment.h>
#include <mosaic/process/ApplicationContainer.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32LibSystemProvider.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"
namespace mosaic::runtime::detail {
bool readFoundationGuestCString(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    std::string& out);
bool foundationTextForGuestStringObject(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    std::string& text, uint64_t* utf8Address = nullptr);
bool isFoundationClassOrSubclass(uint64_t classToken,
                                 uint64_t targetHostClass);
core::Status runFoundationOperation(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t operationToken);
namespace {

bool foundationObjectsEqual(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t left,
    uint64_t right);

// Guest objects keep raw pointers into these arenas for their whole lifetime
// (NSString UTF8String, NSData bytes, ...), so allocations are monotonic and
// cannot be reclaimed. Startup reads plugin metadata files whose cumulative
// size already exceeds the earlier 4 MiB data arena.
constexpr size_t kStringArenaSize = 64U * 1024U * 1024U;
constexpr size_t kDataArenaSize = 64U * 1024U * 1024U;

// Darwin arm64 uses 16 KiB pages. Guests size and align buffers with the
// Foundation page helpers, so report the platform page size even though the
// Win32 allocation granularity is smaller.
constexpr uint64_t kFoundationPageSize = 16U * 1024U;

// Darwin Foundation defines NSNotFound as NSIntegerMax, which is
// 0x7fffffffffffffff on 64-bit rather than UINT64_MAX.
constexpr uint64_t kNSNotFound = 0x7fffffffffffffffULL;

// Foundation's no-copy constructors take ownership of guest malloc buffers.
// This runtime copies the bytes into its own payload, so release the caller's
// buffer immediately when ownership transfers; otherwise every
// -dataUsingEncoding: / no-copy string conversion leaks a guest allocation.
void releaseGuestNoCopyBuffer(uint64_t address) {
    if (address == 0) return;
    if (auto state = win32LibSystemActiveProviderState()) {
        (void)win32LibSystemReleaseGuestMemory(state, address);
    }
}

enum class ObjectKind {
    String,
    Array,
    Set,
    Dictionary,
    MapTable,
    Bundle,
    URL,
    Number,
    Value,
    RegularExpression,
    TextCheckingResult,
    Enumerator,
    Date,
    UserDefaults,
    ProcessInfo,
    Thread,
    FileManager,
    NotificationCenter,
    CharacterSet,
    Data,
    OperationQueue,
    Error,
    IndexSet,
    PropertyListSerialization,
    Scanner,
    Exception,
    Notification,
    RunLoop,
    Timer,
    Locale,
    DateFormatter,
    ISO8601DateFormatter,
    FileHandle,
    Null,
    ValueTransformer,
    DirectoryEnumerator,
    JSONSerialization,
    UUID,
    SortDescriptor,
    Predicate,
    MethodSignature,
    Invocation,
    HashTable,
    Operation,
    Lock,
    Condition,
    FileCoordinator,
    FileWrapper,
    PointerArray,
    Coder,
    DateComponents,
    Calendar,
    TimeZone,
    URLComponents,
    QueryItem,
    Formatter,
    Progress,
    Task,
    Pipe,
    Stream,
    XMLNode,
    XMLParser,
    URLRequest,
    URLSession,
    URLSessionConfiguration,
    URLSessionTask,
    HTTPCookie,
    UndoManager,
    Generic,
};

struct ObjectPayload {
    ObjectKind kind = ObjectKind::Generic;
    std::string text;
    uint64_t utf8Address = 0;
    std::vector<uint64_t> values;
    std::unordered_map<std::string, uint64_t> keyedValues;
    double scalarValue = 0.0;
    std::vector<std::pair<uint32_t, uint32_t>> ranges;
    bool inverted = false;
    int64_t integerValue = 0;
    uint64_t associatedToken = 0;
    uint64_t pointerValue = 0;
    std::string valueType;
    std::string valueBytes;
    std::vector<std::pair<uint64_t, uint64_t>> matchRanges;
    uint64_t regexOptions = 0;
    uint64_t notificationObject = 0;
    uint64_t notificationUserInfo = 0;
    uint64_t targetToken = 0;
    uint64_t selectorToken = 0;
    uint64_t blockToken = 0;
    uint64_t queueToken = 0;
    uint64_t userInfoToken = 0;
    double fireDate = 0.0;
    double timeInterval = 0.0;
    bool repeats = false;
    bool valid = false;
    std::vector<std::string> stringValues;
    int64_t fileDescriptor = -1;
    uint64_t fileOffset = 0;
    bool writable = false;
    std::unordered_map<uint64_t, int64_t> objectCounts;
    bool countedSet = false;
    bool ascending = true;
    bool cancelled = false;
    bool finished = false;
    bool executing = false;
    bool ready = true;
    uint64_t completionBlock = 0;
    uint64_t invocationSignature = 0;
    std::vector<uint64_t> dependencies;
    bool blockOperation = false;
};

struct ConditionState {
    std::recursive_mutex mutex;
    std::condition_variable_any condition;
};

struct MapTableState {
    std::vector<std::pair<uint64_t, uint64_t>> entries;
};

struct MapEnumeratorState {
    uint64_t table = 0;
    size_t index = 0;
};

struct NotificationObserverEntry {
    uint64_t observer = 0;
    uint64_t selector = 0;
    uint64_t nameToken = 0;
    uint64_t objectFilter = 0;
    uint64_t block = 0;
    uint64_t queue = 0;
    std::string name;
    bool matchName = false;
    bool usesBlock = false;
};

struct State {
    std::mutex mutex;
    alignas(16) std::array<uint8_t, kStringArenaSize> stringArena{};
    size_t stringArenaOffset = 0;
    alignas(16) std::array<uint8_t, kDataArenaSize> dataArena{};
    size_t dataArenaOffset = 0;
    std::unordered_map<uint64_t, MapTableState> mapTables;
    std::unordered_map<uint64_t, MapEnumeratorState> mapEnumerators;
    uint64_t nextMapTableToken = 0x4d4150540001ULL;
    uint64_t nextMapEnumeratorToken = 0x4d4150450001ULL;
    uint64_t uncaughtExceptionHandler = 0;
    void* nsObjectClass = nullptr;
    void* nsStringClass = nullptr;
    void* nsMutableStringClass = nullptr;
    void* nsArrayClass = nullptr;
    void* nsMutableArrayClass = nullptr;
    void* nsSetClass = nullptr;
    void* nsMutableSetClass = nullptr;
    void* nsOrderedSetClass = nullptr;
    void* nsMutableOrderedSetClass = nullptr;
    void* nsIndexSetClass = nullptr;
    void* nsMutableIndexSetClass = nullptr;
    void* nsDictionaryClass = nullptr;
    void* nsMutableDictionaryClass = nullptr;
    void* nsMapTableClass = nullptr;
    void* nsBundleClass = nullptr;
    void* nsURLClass = nullptr;
    void* nsValueClass = nullptr;
    void* nsNumberClass = nullptr;
    void* nsConstantArrayClass = nullptr;
    void* nsConstantDictionaryClass = nullptr;
    void* nsConstantIntegerNumberClass = nullptr;
    void* nsConstantDoubleNumberClass = nullptr;
    void* nsRegularExpressionClass = nullptr;
    void* nsTextCheckingResultClass = nullptr;
    void* nsEnumeratorClass = nullptr;
    void* nsUserDefaultsClass = nullptr;
    void* nsProcessInfoClass = nullptr;
    void* nsThreadClass = nullptr;
    void* nsNotificationCenterClass = nullptr;
    void* nsDateClass = nullptr;
    void* nsFileManagerClass = nullptr;
    void* nsConstantStringClass = nullptr;
    void* nsCharacterSetClass = nullptr;
    void* nsMutableCharacterSetClass = nullptr;
    void* nsDataClass = nullptr;
    void* nsMutableDataClass = nullptr;
    void* nsOperationQueueClass = nullptr;
    void* nsErrorClass = nullptr;
    void* nsPropertyListSerializationClass = nullptr;
    void* nsScannerClass = nullptr;
    void* nsExceptionClass = nullptr;
    void* nsDecimalNumberClass = nullptr;
    void* nsNotificationClass = nullptr;
    void* nsDistributedNotificationCenterClass = nullptr;
    void* nsRunLoopClass = nullptr;
    void* nsTimerClass = nullptr;
    void* nsLocaleClass = nullptr;
    void* nsDateFormatterClass = nullptr;
    void* nsISO8601DateFormatterClass = nullptr;
    void* nsFileHandleClass = nullptr;
    void* nsNullClass = nullptr;
    void* nsValueTransformerClass = nullptr;
    void* nsDirectoryEnumeratorClass = nullptr;
    void* nsJSONSerializationClass = nullptr;
    void* nsUUIDClass = nullptr;
    void* nsSortDescriptorClass = nullptr;
    void* nsPredicateClass = nullptr;
    void* nsMethodSignatureClass = nullptr;
    void* nsInvocationClass = nullptr;
    void* nsCountedSetClass = nullptr;
    void* nsHashTableClass = nullptr;
    void* nsOperationClass = nullptr;
    void* nsBlockOperationClass = nullptr;
    void* nsLockClass = nullptr;
    void* nsRecursiveLockClass = nullptr;
    void* nsConditionClass = nullptr;
    void* nsFileCoordinatorClass = nullptr;
    void* nsFileWrapperClass = nullptr;
    void* nsPointerArrayClass = nullptr;
    void* nsCoderClass = nullptr;
    void* nsKeyedArchiverClass = nullptr;
    void* nsKeyedUnarchiverClass = nullptr;
    void* nsArchiverClass = nullptr;
    void* nsUnarchiverClass = nullptr;
    void* nsDateComponentsClass = nullptr;
    void* nsCalendarClass = nullptr;
    void* nsTimeZoneClass = nullptr;
    void* nsURLComponentsClass = nullptr;
    void* nsURLQueryItemClass = nullptr;
    void* nsFormatterClass = nullptr;
    void* nsNumberFormatterClass = nullptr;
    void* nsByteCountFormatterClass = nullptr;
    void* nsListFormatterClass = nullptr;
    void* nsProgressClass = nullptr;
    void* nsTaskClass = nullptr;
    void* nsPipeClass = nullptr;
    void* nsStreamClass = nullptr;
    void* nsInputStreamClass = nullptr;
    void* nsOutputStreamClass = nullptr;
    void* nsXMLNodeClass = nullptr;
    void* nsXMLElementClass = nullptr;
    void* nsXMLDocumentClass = nullptr;
    void* nsXMLParserClass = nullptr;
    void* nsURLRequestClass = nullptr;
    void* nsMutableURLRequestClass = nullptr;
    void* nsURLSessionClass = nullptr;
    void* nsURLSessionConfigurationClass = nullptr;
    void* nsURLSessionTaskClass = nullptr;
    void* nsHTTPCookieClass = nullptr;
    void* nsUndoManagerClass = nullptr;
    std::unordered_map<std::string, uint64_t> archiveRoots;
    std::unordered_map<std::string,
                       std::unordered_map<std::string, uint64_t>>
        archiveFields;
    uint64_t nextArchiveId = 1;
    std::mutex synchronizationMutex;
    std::unordered_map<uint64_t, std::shared_ptr<std::recursive_mutex>> lockStates;
    std::unordered_map<uint64_t, std::shared_ptr<ConditionState>> conditionStates;
    std::unordered_map<std::string, uint64_t> errorUserInfoProviders;
    std::unordered_map<uint64_t, std::vector<NotificationObserverEntry>>
        notificationObservers;
    uint64_t notificationCenterObject = 0;
    uint64_t distributedNotificationCenterObject = 0;
    uint64_t currentRunLoop = 0;
    uint64_t mainRunLoop = 0;
    std::vector<uint64_t> runLoopTimers;
    uint64_t nullObjectToken = 0;
    uint64_t currentLocaleToken = 0;
    std::unordered_map<std::string, uint64_t> valueTransformers;
    std::unordered_map<std::string,
                       std::unordered_map<std::string, uint64_t>>
        persistentDomains;
    uint64_t mainOperationQueue = 0;
    uint64_t fileManagerObject = 0;
    uint64_t standardUserDefaults = 0;
    uint64_t mainBundle = 0;
    std::string bundlePath;
    std::string executablePath;
    std::string bundleIdentifier;
    uint64_t processInfo = 0;
    uint64_t currentThread = 0;
    uint64_t threadDictionary = 0;
    uint64_t processEnvironment = 0;
    uint64_t processNameObject = 0;
    std::string processName = "mosaic";
    std::unordered_map<uint64_t, ObjectPayload> objects;
    std::unordered_map<uint64_t, uint64_t> classNameStrings;
    std::unordered_map<std::string, uint64_t> defaultObjects;
    std::unordered_map<std::string, uint64_t> defaultScalars;
    std::unordered_map<std::string, double> defaultDoubles;
    std::unordered_map<std::string, uint64_t> bundlesByPath;
    std::unordered_map<std::string, uint64_t> characterSets;
};

State& state() {
    static State value;
    return value;
}

std::mutex gFoundationGuestCallbackMutex;
Win32FoundationGuestCallback gFoundationGuestCallback;

core::Status invokeFoundationGuestFunction(
    uint64_t function, const std::array<uint64_t, 8>& arguments,
    size_t argumentCount, uint64_t& result) {
    Win32FoundationGuestCallback callback;
    {
        std::lock_guard lock(gFoundationGuestCallbackMutex);
        callback = gFoundationGuestCallback;
    }
    if (!callback) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "Foundation guest callback invoker is unavailable");
    }
    return callback(function, arguments, argumentCount, result);
}

core::Status invokeFoundationGuestBlock(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t block,
    const std::array<uint64_t, 8>& userArguments, size_t userArgumentCount,
    uint64_t& result) {
    if (block == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Foundation callback block is null");
    }
    const auto* header = readableGuestBytes(frame, block, 24);
    if (header == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Foundation callback block is unmapped");
    }
    uint64_t invoke = 0;
    std::memcpy(&invoke, header + 16, sizeof(invoke));
    if (invoke == 0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Foundation callback block has no invoke pointer");
    }
    std::array<uint64_t, 8> arguments{};
    arguments[0] = block;
    for (size_t i = 0; i < userArgumentCount && i + 1 < arguments.size(); ++i) {
        arguments[i + 1] = userArguments[i];
    }
    return invokeFoundationGuestFunction(invoke, arguments, userArgumentCount + 1,
                                         result);
}

struct EnumerationStopSlots {
    std::array<uint64_t, 32> values{};
    size_t next = 0;
    bool registered = false;
};
thread_local EnumerationStopSlots tlsEnumerationStops;

uint64_t* acquireEnumerationStop() {
    auto& slots = tlsEnumerationStops;
    if (!slots.registered) {
        const uint64_t address =
            reinterpret_cast<uint64_t>(slots.values.data());
        const size_t size = sizeof(slots.values);
        exec::registerHostReadableRange(address, size);
        exec::registerHostWritableRange(address, size);
        slots.registered = true;
    }
    if (slots.next >= slots.values.size()) return nullptr;
    uint64_t* slot = &slots.values[slots.next++];
    *slot = 0;
    return slot;
}

void releaseEnumerationStop(uint64_t*) {
    auto& slots = tlsEnumerationStops;
    if (slots.next != 0) --slots.next;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

std::string normalizeFoundationPath(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    if (path.size() >= 3 &&
        ((path[0] >= 'A' && path[0] <= 'Z') ||
         (path[0] >= 'a' && path[0] <= 'z')) &&
        path[1] == ':' && path[2] == '/') {
        path.insert(path.begin(), '/');
    }
    return path;
}

std::string resolveBrokenFrameworkSymlink(const std::string& path) {
    constexpr std::string_view kFrameworkMarker = ".framework/";
    size_t searchStart = 0;
    while (true) {
        const size_t marker = path.find(kFrameworkMarker, searchStart);
        if (marker == std::string::npos) return path;
        const size_t componentStart = marker + kFrameworkMarker.size();
        const size_t componentEnd = path.find('/', componentStart);
        const std::string component = path.substr(
            componentStart, componentEnd == std::string::npos
                ? std::string::npos : componentEnd - componentStart);
        if (!component.empty() && component != "Versions" &&
            component != "Contents") {
            const std::string tail = componentEnd == std::string::npos
                ? std::string() : path.substr(componentEnd);
            const std::string frameworkRoot = path.substr(0, componentStart);
            std::error_code error;
            const std::string current =
                frameworkRoot + "Versions/Current/" + component + tail;
            error.clear();
            if (std::filesystem::exists(
                    std::filesystem::path(current), error)) {
                return current;
            }
            const std::filesystem::path versions =
                std::filesystem::path(frameworkRoot) / "Versions";
            error.clear();
            if (std::filesystem::is_directory(versions, error)) {
                std::filesystem::directory_iterator iterator(versions, error);
                if (!error) {
                    for (const auto end = std::filesystem::directory_iterator();
                         iterator != end; iterator.increment(error)) {
                        if (error) break;
                        const std::string candidate =
                            (iterator->path() / component).generic_string() +
                            tail;
                        error.clear();
                        if (std::filesystem::exists(
                                std::filesystem::path(candidate), error)) {
                            return candidate;
                        }
                    }
                }
            }
        }
        searchStart = componentStart;
    }
}

std::string hostPathForFoundationPath(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    if (path.size() >= 3 && path[0] == '/' &&
        ((path[1] >= 'A' && path[1] <= 'Z') ||
         (path[1] >= 'a' && path[1] <= 'z')) &&
        path[2] == ':') {
        path.erase(0, 1);
    }
    if (path.find(".framework/") != std::string::npos) {
        std::error_code error;
        if (!std::filesystem::exists(std::filesystem::path(path), error)) {
            path = resolveBrokenFrameworkSymlink(path);
        }
    }
    return path;
}

bool traceFoundationPlugin() {
    static const bool enabled = [] {
        const char* value = std::getenv("MOSAIC_TRACE_PLUGIN");
        return value != nullptr && value[0] != '\0' && value[0] != '0';
    }();
    return enabled;
}

core::Status ensureClasses() {
    auto& value = state();
    if (value.nsObjectClass != nullptr && value.nsStringClass != nullptr &&
        value.nsMutableStringClass != nullptr &&
        value.nsArrayClass != nullptr && value.nsMutableArrayClass != nullptr &&
        value.nsSetClass != nullptr && value.nsMutableSetClass != nullptr &&
        value.nsOrderedSetClass != nullptr &&
        value.nsMutableOrderedSetClass != nullptr &&
        value.nsIndexSetClass != nullptr &&
        value.nsMutableIndexSetClass != nullptr &&
        value.nsDictionaryClass != nullptr &&
        value.nsMutableDictionaryClass != nullptr &&
        value.nsMapTableClass != nullptr && value.nsBundleClass != nullptr &&
        value.nsURLClass != nullptr && value.nsValueClass != nullptr &&
        value.nsNumberClass != nullptr &&
        value.nsConstantArrayClass != nullptr &&
        value.nsConstantDictionaryClass != nullptr &&
        value.nsConstantIntegerNumberClass != nullptr &&
        value.nsConstantDoubleNumberClass != nullptr &&
        value.nsRegularExpressionClass != nullptr &&
        value.nsTextCheckingResultClass != nullptr &&
        value.nsEnumeratorClass != nullptr &&
        value.nsUserDefaultsClass != nullptr && value.nsProcessInfoClass != nullptr &&
        value.nsThreadClass != nullptr &&
        value.nsNotificationCenterClass != nullptr &&
        value.nsDateClass != nullptr && value.nsFileManagerClass != nullptr &&
        value.nsConstantStringClass != nullptr &&
        value.nsCharacterSetClass != nullptr &&
        value.nsMutableCharacterSetClass != nullptr &&
        value.nsDataClass != nullptr && value.nsMutableDataClass != nullptr &&
        value.nsOperationQueueClass != nullptr &&
        value.nsErrorClass != nullptr &&
        value.nsPropertyListSerializationClass != nullptr &&
        value.nsScannerClass != nullptr &&
        value.nsExceptionClass != nullptr &&
        value.nsDecimalNumberClass != nullptr &&
        value.nsNotificationClass != nullptr &&
        value.nsDistributedNotificationCenterClass != nullptr &&
        value.nsRunLoopClass != nullptr &&
        value.nsTimerClass != nullptr &&
        value.nsLocaleClass != nullptr &&
        value.nsDateFormatterClass != nullptr &&
        value.nsISO8601DateFormatterClass != nullptr &&
        value.nsFileHandleClass != nullptr &&
        value.nsNullClass != nullptr &&
        value.nsValueTransformerClass != nullptr &&
        value.nsDirectoryEnumeratorClass != nullptr &&
        value.nsJSONSerializationClass != nullptr &&
        value.nsUUIDClass != nullptr &&
        value.nsSortDescriptorClass != nullptr &&
        value.nsPredicateClass != nullptr &&
        value.nsMethodSignatureClass != nullptr &&
        value.nsInvocationClass != nullptr &&
        value.nsCountedSetClass != nullptr &&
        value.nsHashTableClass != nullptr &&
        value.nsOperationClass != nullptr &&
        value.nsBlockOperationClass != nullptr &&
        value.nsLockClass != nullptr &&
        value.nsRecursiveLockClass != nullptr &&
        value.nsConditionClass != nullptr &&
        value.nsFileCoordinatorClass != nullptr &&
        value.nsFileWrapperClass != nullptr &&
        value.nsPointerArrayClass != nullptr &&
        value.nsCoderClass != nullptr &&
        value.nsKeyedArchiverClass != nullptr &&
        value.nsKeyedUnarchiverClass != nullptr &&
        value.nsArchiverClass != nullptr &&
        value.nsUnarchiverClass != nullptr &&
        value.nsDateComponentsClass != nullptr &&
        value.nsCalendarClass != nullptr &&
        value.nsTimeZoneClass != nullptr &&
        value.nsURLComponentsClass != nullptr &&
        value.nsURLQueryItemClass != nullptr &&
        value.nsFormatterClass != nullptr &&
        value.nsNumberFormatterClass != nullptr &&
        value.nsByteCountFormatterClass != nullptr &&
        value.nsListFormatterClass != nullptr &&
        value.nsProgressClass != nullptr &&
        value.nsTaskClass != nullptr &&
        value.nsPipeClass != nullptr &&
        value.nsStreamClass != nullptr &&
        value.nsInputStreamClass != nullptr &&
        value.nsOutputStreamClass != nullptr &&
        value.nsXMLNodeClass != nullptr &&
        value.nsXMLElementClass != nullptr &&
        value.nsXMLDocumentClass != nullptr &&
        value.nsXMLParserClass != nullptr &&
        value.nsURLRequestClass != nullptr &&
        value.nsMutableURLRequestClass != nullptr &&
        value.nsURLSessionClass != nullptr &&
        value.nsURLSessionConfigurationClass != nullptr &&
        value.nsURLSessionTaskClass != nullptr &&
        value.nsHTTPCookieClass != nullptr &&
        value.nsUndoManagerClass != nullptr)
        return core::Status::ok();

    auto status = objc::ensureWindowsHostClass(
        "NSObject", {}, value.nsObjectClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSString", "NSObject", value.nsStringClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableString", "NSString", value.nsMutableStringClass);
    if (!status) return status;
    // Guest __cfstring constants carry CFConstantStringClassReference in their
    // isa slot; the loader binds that data import to this host class. The
    // constant's text is read from the guest struct, not from an object map.
    status = objc::ensureWindowsHostClass(
        "NSConstantString", "NSString", value.nsConstantStringClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSArray", "NSObject", value.nsArrayClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableArray", "NSArray", value.nsMutableArrayClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDictionary", "NSObject", value.nsDictionaryClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableDictionary", "NSDictionary", value.nsMutableDictionaryClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSSet", "NSObject", value.nsSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableSet", "NSSet", value.nsMutableSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSOrderedSet", "NSObject", value.nsOrderedSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableOrderedSet", "NSOrderedSet", value.nsMutableOrderedSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSIndexSet", "NSObject", value.nsIndexSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableIndexSet", "NSIndexSet", value.nsMutableIndexSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMapTable", "NSObject", value.nsMapTableClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSBundle", "NSObject", value.nsBundleClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSURL", "NSObject", value.nsURLClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSValue", "NSObject", value.nsValueClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSNumber", "NSValue", value.nsNumberClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDecimalNumber", "NSNumber", value.nsDecimalNumberClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSConstantArray", "NSArray", value.nsConstantArrayClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSConstantDictionary", "NSDictionary", value.nsConstantDictionaryClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSConstantIntegerNumber", "NSNumber",
        value.nsConstantIntegerNumberClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSConstantDoubleNumber", "NSNumber",
        value.nsConstantDoubleNumberClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSUserDefaults", "NSObject", value.nsUserDefaultsClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSThread", "NSObject", value.nsThreadClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSProcessInfo", "NSObject", value.nsProcessInfoClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSNotificationCenter", "NSObject", value.nsNotificationCenterClass);
    if (!status) return status;
    status = win32FoundationPrepareHostClass(
        "NSNotificationCenter", value.nsNotificationCenterClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDate", "NSObject", value.nsDateClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSFileManager", "NSObject", value.nsFileManagerClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSCharacterSet", "NSObject", value.nsCharacterSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableCharacterSet", "NSCharacterSet", value.nsMutableCharacterSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSData", "NSObject", value.nsDataClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableData", "NSData", value.nsMutableDataClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSOperationQueue", "NSObject", value.nsOperationQueueClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSRegularExpression", "NSObject", value.nsRegularExpressionClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSTextCheckingResult", "NSObject", value.nsTextCheckingResultClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSEnumerator", "NSObject", value.nsEnumeratorClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSPropertyListSerialization", "NSObject",
        value.nsPropertyListSerializationClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSScanner", "NSObject", value.nsScannerClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSException", "NSObject", value.nsExceptionClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSError", "NSObject", value.nsErrorClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSNotification", "NSObject", value.nsNotificationClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDistributedNotificationCenter", "NSNotificationCenter",
        value.nsDistributedNotificationCenterClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSRunLoop", "NSObject", value.nsRunLoopClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSTimer", "NSObject", value.nsTimerClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSLocale", "NSObject", value.nsLocaleClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDateFormatter", "NSObject", value.nsDateFormatterClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSISO8601DateFormatter", "NSObject",
        value.nsISO8601DateFormatterClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSFileHandle", "NSObject", value.nsFileHandleClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSNull", "NSObject", value.nsNullClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSValueTransformer", "NSObject", value.nsValueTransformerClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDirectoryEnumerator", "NSEnumerator",
        value.nsDirectoryEnumeratorClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSJSONSerialization", "NSObject", value.nsJSONSerializationClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSUUID", "NSObject", value.nsUUIDClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSSortDescriptor", "NSObject", value.nsSortDescriptorClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSPredicate", "NSObject", value.nsPredicateClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMethodSignature", "NSObject", value.nsMethodSignatureClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSInvocation", "NSObject", value.nsInvocationClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSCountedSet", "NSMutableSet", value.nsCountedSetClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSHashTable", "NSObject", value.nsHashTableClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSOperation", "NSObject", value.nsOperationClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSBlockOperation", "NSOperation", value.nsBlockOperationClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSLock", "NSObject", value.nsLockClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSRecursiveLock", "NSObject", value.nsRecursiveLockClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSCondition", "NSObject", value.nsConditionClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSFileCoordinator", "NSObject", value.nsFileCoordinatorClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSFileWrapper", "NSObject", value.nsFileWrapperClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSPointerArray", "NSObject", value.nsPointerArrayClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSCoder", "NSObject", value.nsCoderClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSKeyedArchiver", "NSCoder", value.nsKeyedArchiverClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSKeyedUnarchiver", "NSCoder", value.nsKeyedUnarchiverClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSArchiver", "NSCoder", value.nsArchiverClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSUnarchiver", "NSCoder", value.nsUnarchiverClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSDateComponents", "NSObject", value.nsDateComponentsClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSCalendar", "NSObject", value.nsCalendarClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSTimeZone", "NSObject", value.nsTimeZoneClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSURLComponents", "NSObject", value.nsURLComponentsClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSURLQueryItem", "NSObject", value.nsURLQueryItemClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSFormatter", "NSObject", value.nsFormatterClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSNumberFormatter", "NSFormatter", value.nsNumberFormatterClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSByteCountFormatter", "NSFormatter", value.nsByteCountFormatterClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSListFormatter", "NSFormatter", value.nsListFormatterClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSProgress", "NSObject", value.nsProgressClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSTask", "NSObject", value.nsTaskClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSPipe", "NSObject", value.nsPipeClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSStream", "NSObject", value.nsStreamClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSInputStream", "NSStream", value.nsInputStreamClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSOutputStream", "NSStream", value.nsOutputStreamClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSXMLNode", "NSObject", value.nsXMLNodeClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSXMLElement", "NSXMLNode", value.nsXMLElementClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSXMLDocument", "NSXMLNode", value.nsXMLDocumentClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSXMLParser", "NSObject", value.nsXMLParserClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSURLRequest", "NSObject", value.nsURLRequestClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSMutableURLRequest", "NSURLRequest", value.nsMutableURLRequestClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSURLSession", "NSObject", value.nsURLSessionClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSURLSessionConfiguration", "NSObject",
        value.nsURLSessionConfigurationClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSURLSessionTask", "NSObject", value.nsURLSessionTaskClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSHTTPCookie", "NSObject", value.nsHTTPCookieClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "NSUndoManager", "NSObject", value.nsUndoManagerClass);
    if (!status) return status;

    const auto addProtocol = [](void* cls, std::string_view name) {
        (void)objc::ensureWindowsHostClassConformsToProtocol(cls, name);
    };
    addProtocol(value.nsObjectClass, "NSObject");
    for (void* cls :
         {value.nsStringClass, value.nsMutableStringClass,
          value.nsConstantStringClass, value.nsArrayClass,
          value.nsMutableArrayClass, value.nsConstantArrayClass,
          value.nsDictionaryClass, value.nsMutableDictionaryClass,
          value.nsConstantDictionaryClass, value.nsSetClass,
          value.nsMutableSetClass, value.nsCountedSetClass,
          value.nsOrderedSetClass, value.nsMutableOrderedSetClass,
          value.nsIndexSetClass, value.nsMutableIndexSetClass,
          value.nsURLClass, value.nsValueClass, value.nsNumberClass,
          value.nsDecimalNumberClass, value.nsConstantIntegerNumberClass,
          value.nsConstantDoubleNumberClass, value.nsDataClass,
          value.nsMutableDataClass, value.nsDateClass,
          value.nsCharacterSetClass, value.nsMutableCharacterSetClass,
          value.nsLocaleClass, value.nsTimeZoneClass, value.nsUUIDClass,
          value.nsURLRequestClass, value.nsMutableURLRequestClass,
          value.nsErrorClass}) {
        addProtocol(cls, "NSCopying");
    }
    return core::Status::ok();
}

template <typename T>
bool readGuestScalar(const exec::AArch64GuestServiceCallFrame& frame,
                     uint64_t address, T& out) noexcept {
    const auto* bytes = readableGuestBytes(frame, address, sizeof(T));
    if (bytes == nullptr) return false;
    std::memcpy(&out, bytes, sizeof(T));
    return true;
}

uint64_t allocateUtf8Locked(State& value, std::string_view text) {
    const size_t size = text.size() + 1U;
    const size_t aligned = (value.stringArenaOffset + 7U) & ~size_t{7U};
    if (aligned > value.stringArena.size() ||
        size > value.stringArena.size() - aligned) return 0;

    auto* destination = value.stringArena.data() + aligned;
    if (!text.empty()) std::memcpy(destination, text.data(), text.size());
    destination[text.size()] = '\0';
    value.stringArenaOffset = aligned + size;
    return reinterpret_cast<uint64_t>(destination);
}

uint64_t createString(std::string text, bool mutableString = false) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(
        mutableString ? state().nsMutableStringClass : state().nsStringClass);
    if (object == nullptr) return 0;

    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    const uint64_t utf8 = allocateUtf8Locked(state(), text);
    if (utf8 == 0) return 0;

    state().objects.emplace(token, ObjectPayload{
        ObjectKind::String, std::move(text), utf8, {}});
    return token;
}

uint64_t createDataObject(std::string bytes, bool mutableData = false) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(
        mutableData ? state().nsMutableDataClass : state().nsDataClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    const size_t size = bytes.empty() ? 1 : bytes.size();
    const size_t aligned = (state().dataArenaOffset + 15U) & ~size_t{15U};
    if (aligned > state().dataArena.size() ||
        size > state().dataArena.size() - aligned) {
        return 0;
    }
    auto* destination = state().dataArena.data() + aligned;
    std::memset(destination, 0, size);
    if (!bytes.empty()) {
        std::memcpy(destination, bytes.data(), bytes.size());
    }
    state().dataArenaOffset = aligned + size;
    ObjectPayload payload;
    payload.kind = ObjectKind::Data;
    payload.text = std::move(bytes);
    payload.utf8Address = reinterpret_cast<uint64_t>(destination);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createOperationQueueObject() {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsOperationQueueClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::OperationQueue;
    payload.scalarValue = -1.0;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createErrorObject(std::string domain, int64_t code,
                           uint64_t userInfo = 0) {
    if (!ensureClasses()) return 0;
    // NSError is toll-free bridged with CFError and has a documented direct
    // field layout used by Swift's runtime and CFError: code at +0x10,
    // domain at +0x18 and userInfo at +0x20. Allocate backing bytes so guest
    // code performing those direct loads observes the real object fields.
    void* object = objc::createWindowsHostObject(state().nsErrorClass, 0x28);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    const uint64_t domainToken = createString(domain);
    auto* fields = reinterpret_cast<uint64_t*>(object);
    fields[2] = static_cast<uint64_t>(code);
    fields[3] = domainToken;
    fields[4] = userInfo;
    ObjectPayload payload;
    payload.kind = ObjectKind::Error;
    payload.text = std::move(domain);
    payload.integerValue = code;
    payload.associatedToken = userInfo;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createScannerObject(std::string text) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsScannerClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Scanner;
    payload.text = std::move(text);
    // NSScanner stores the scan location here as a UTF-8 byte offset; public
    // scanLocation accessors translate it to/from UTF-16 string indices.
    payload.integerValue = 0;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createExceptionObject(std::string name, std::string reason,
                               uint64_t userInfo = 0) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsExceptionClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Exception;
    payload.text = std::move(name);
    // NSException reuses the otherwise unused valueBytes slot for its reason
    // string and associatedToken for its userInfo dictionary.
    payload.valueBytes = std::move(reason);
    payload.associatedToken = userInfo;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

double laneDouble(const exec::AArch64GuestServiceCallFrame& frame, size_t index);
void setLaneDouble(exec::AArch64GuestServiceCallFrame& frame, size_t index,
                   double value);

uint64_t allocateFoundationCString(std::string_view text) {
    if (!ensureClasses()) return 0;
    std::lock_guard lock(state().mutex);
    return allocateUtf8Locked(state(), text);
}

uint64_t createGenericTokenObject() {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsObjectClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, ObjectPayload{ObjectKind::Generic});
    return token;
}

uint64_t createNotificationObject(std::string name, uint64_t objectToken,
                                  uint64_t userInfoToken) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsNotificationClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Notification;
    payload.text = std::move(name);
    payload.notificationObject = objectToken;
    payload.notificationUserInfo = userInfoToken;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

core::Status invokeFoundationGuestSelector(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    uint64_t selector, const std::array<uint64_t, 8>& extraArguments,
    size_t extraArgumentCount, uint64_t& result) {
    result = 0;
    if (receiver == 0 || selector == 0) return core::Status::ok();
    std::array<uint64_t, 8> arguments{};
    arguments[0] = receiver;
    arguments[1] = selector;
    for (size_t index = 0;
         index < extraArgumentCount && index + 2 < arguments.size(); ++index) {
        arguments[index + 2] = extraArguments[index];
    }
    if (const auto method = objc::resolveWindowsHostMethod(receiver, selector);
        method.has_value()) {
        if (method->blockImplementation != 0) {
            std::array<uint64_t, 8> userArguments{};
            userArguments[0] = receiver;
            for (size_t index = 0;
                 index < extraArgumentCount && index + 1 < userArguments.size();
                 ++index) {
                userArguments[index + 1] = extraArguments[index];
            }
            return invokeFoundationGuestBlock(
                frame, method->blockImplementation, userArguments,
                extraArgumentCount + 1, result);
        }
        if (!method->hostDispatch && !method->hostStub &&
            method->implementation != 0) {
            return invokeFoundationGuestFunction(
                method->implementation, arguments, extraArgumentCount + 2,
                result);
        }
        if (method->hostDispatch || method->hostStub) {
            return core::Status::ok();
        }
    }
    uint64_t classToken = 0;
    if (!objc::windowsObjectOptClassToken(receiver, classToken) ||
        classToken == 0) {
        uint64_t isa = 0;
        if (readGuestScalar(frame, receiver, isa) && isa != 0) {
            classToken = objc::windowsRuntimeClassIdentity(isa);
        }
    }
    if (classToken == 0) return core::Status::ok();
    const auto method = objc::resolveMethod(classToken, selector, false);
    if (!method.has_value()) return core::Status::ok();
    if (method->blockImplementation != 0) {
        std::array<uint64_t, 8> userArguments{};
        userArguments[0] = receiver;
        for (size_t index = 0;
             index < extraArgumentCount && index + 1 < userArguments.size();
             ++index) {
            userArguments[index + 1] = extraArguments[index];
        }
        return invokeFoundationGuestBlock(
            frame, method->blockImplementation, userArguments,
            extraArgumentCount + 1, result);
    }
    if (method->implementation != 0) {
        return invokeFoundationGuestFunction(
            method->implementation, arguments, extraArgumentCount + 2, result);
    }
    return core::Status::ok();
}

void writeGuestPointerValue(const exec::AArch64GuestServiceCallFrame& frame,
                            uint64_t address, uint64_t value) {
    if (address == 0) return;
    auto* out = writableGuestBytes(frame, address, sizeof(value));
    if (out != nullptr) std::memcpy(out, &value, sizeof(value));
}

void clearFoundationGuestErrorPointer(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t errorPointer) {
    writeGuestPointerValue(frame, errorPointer, 0);
}

void writeFoundationGuestErrorToken(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t errorPointer,
    int64_t code, std::string_view domain = "NSCocoaErrorDomain") {
    if (errorPointer == 0) return;
    const uint64_t token = createErrorObject(std::string(domain), code);
    writeGuestPointerValue(frame, errorPointer, token);
}

enum class FoundationFileReadResult { Ok, TooLarge, NotFound, Failed };

FoundationFileReadResult readFoundationFileData(std::string_view path,
                                                std::string& bytes) {
    bytes.clear();
    if (path.empty()) return FoundationFileReadResult::NotFound;
    const std::filesystem::path hostPath(
        hostPathForFoundationPath(std::string(path)));
    std::error_code existsError;
    const bool exists = std::filesystem::exists(hostPath, existsError);
    std::ifstream input(hostPath, std::ios::binary);
    if (!input) {
        return (exists || static_cast<bool>(existsError))
            ? FoundationFileReadResult::Failed
            : FoundationFileReadResult::NotFound;
    }
    bytes.assign(std::istreambuf_iterator<char>(input),
                 std::istreambuf_iterator<char>());
    if (bytes.size() > kDataArenaSize) {
        bytes.clear();
        return FoundationFileReadResult::TooLarge;
    }
    return FoundationFileReadResult::Ok;
}

uint64_t mainOperationQueueObject() {
    {
        std::lock_guard lock(state().mutex);
        if (state().mainOperationQueue != 0) return state().mainOperationQueue;
    }
    const uint64_t token = createOperationQueueObject();
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().mainOperationQueue == 0) state().mainOperationQueue = token;
    return state().mainOperationQueue;
}

void addCharacterRange(ObjectPayload& payload, uint32_t first, uint32_t last) {
    if (first <= last) payload.ranges.emplace_back(first, last);
}

void addCharacterString(ObjectPayload& payload, std::string_view characters) {
    for (const char ch : characters) {
        const auto value = static_cast<uint32_t>(
            static_cast<unsigned char>(ch));
        addCharacterRange(payload, value, value);
    }
}

void addAlphanumericRanges(ObjectPayload& payload) {
    addCharacterRange(payload, '0', '9');
    addCharacterRange(payload, 'A', 'Z');
    addCharacterRange(payload, 'a', 'z');
}

bool characterSetContains(const ObjectPayload& payload, uint32_t codePoint) {
    bool found = false;
    for (const auto& [first, last] : payload.ranges) {
        if (codePoint >= first && codePoint <= last) {
            found = true;
            break;
        }
    }
    return payload.inverted ? !found : found;
}

uint64_t createCharacterSetObject(ObjectPayload payload) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsCharacterSetClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    payload.kind = ObjectKind::CharacterSet;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

template <typename Builder>
uint64_t cachedCharacterSet(std::string_view key, Builder&& builder) {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().characterSets.find(std::string(key));
            found != state().characterSets.end()) {
            return found->second;
        }
    }
    ObjectPayload payload;
    payload.kind = ObjectKind::CharacterSet;
    builder(payload);
    void* object = objc::createWindowsHostObject(state().nsCharacterSetClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    const auto [entry, inserted] =
        state().characterSets.emplace(std::string(key), token);
    if (!inserted) return entry->second;
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t characterSetWithRanges(std::string_view key,
                                const std::vector<std::pair<uint32_t, uint32_t>>& ranges) {
    return cachedCharacterSet(key, [&](ObjectPayload& payload) {
        payload.ranges = ranges;
    });
}

bool decodeUtf8CodePoint(std::string_view text, size_t& offset, uint32_t& codePoint) {
    if (offset >= text.size()) return false;
    const auto first = static_cast<unsigned char>(text[offset]);
    size_t length = 0;
    uint32_t value = 0;
    if (first < 0x80) {
        length = 1;
        value = first;
    } else if ((first & 0xe0) == 0xc0) {
        length = 2;
        value = first & 0x1f;
    } else if ((first & 0xf0) == 0xe0) {
        length = 3;
        value = first & 0x0f;
    } else if ((first & 0xf8) == 0xf0) {
        length = 4;
        value = first & 0x07;
    } else {
        ++offset;
        codePoint = first;
        return true;
    }
    if (offset + length > text.size()) {
        ++offset;
        codePoint = first;
        return true;
    }
    for (size_t index = 1; index < length; ++index) {
        const auto next = static_cast<unsigned char>(text[offset + index]);
        if ((next & 0xc0) != 0x80) {
            ++offset;
            codePoint = first;
            return true;
        }
        value = (value << 6) | (next & 0x3f);
    }
    offset += length;
    codePoint = value;
    return true;
}

void appendUtf8CodePoint(std::string& out, uint32_t codePoint) {
    if (codePoint <= 0x7f) {
        out.push_back(static_cast<char>(codePoint));
    } else if (codePoint <= 0x7ff) {
        out.push_back(static_cast<char>(0xc0 | (codePoint >> 6)));
        out.push_back(static_cast<char>(0x80 | (codePoint & 0x3f)));
    } else if (codePoint <= 0xffff) {
        out.push_back(static_cast<char>(0xe0 | (codePoint >> 12)));
        out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (codePoint & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (codePoint >> 18)));
        out.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (codePoint & 0x3f)));
    }
}

std::string utf16LeToUtf8(const uint8_t* bytes, size_t units) {
    std::string result;
    if (bytes == nullptr || units == 0) return result;
    for (size_t index = 0; index < units; ++index) {
        uint32_t unit = static_cast<uint32_t>(bytes[index * 2]) |
                        (static_cast<uint32_t>(bytes[index * 2 + 1]) << 8);
        if (unit >= 0xd800 && unit <= 0xdbff && index + 1 < units) {
            const uint32_t low =
                static_cast<uint32_t>(bytes[(index + 1) * 2]) |
                (static_cast<uint32_t>(bytes[(index + 1) * 2 + 1]) << 8);
            if (low >= 0xdc00 && low <= 0xdfff) {
                unit = 0x10000 + ((unit - 0xd800) << 10) + (low - 0xdc00);
                ++index;
            }
        }
        if (unit >= 0xd800 && unit <= 0xdfff) unit = 0xfffd;
        appendUtf8CodePoint(result, unit);
    }
    return result;
}

bool decodeFoundationStringBytes(std::string_view input, uint64_t encoding,
                                  std::string& out, uint64_t& usedEncoding) {
  out.clear();
  usedEncoding = encoding;
  if (encoding == 0) {
    if (input.size() >= 3 &&
        static_cast<unsigned char>(input[0]) == 0xEF &&
        static_cast<unsigned char>(input[1]) == 0xBB &&
        static_cast<unsigned char>(input[2]) == 0xBF) {
      encoding = 4;
      input.remove_prefix(3);
    } else if (input.size() >= 2 &&
               static_cast<unsigned char>(input[0]) == 0xFF &&
               static_cast<unsigned char>(input[1]) == 0xFE) {
      encoding = 0x94000100ULL;
      input.remove_prefix(2);
    } else if (input.size() >= 2 &&
               static_cast<unsigned char>(input[0]) == 0xFE &&
               static_cast<unsigned char>(input[1]) == 0xFF) {
      encoding = 0x90000100ULL;
      input.remove_prefix(2);
    } else {
      encoding = 4;
    }
    usedEncoding = encoding;
  }
  if (encoding == 4) {
    if (input.size() >= 3 &&
        static_cast<unsigned char>(input[0]) == 0xEF &&
        static_cast<unsigned char>(input[1]) == 0xBB &&
        static_cast<unsigned char>(input[2]) == 0xBF) {
      input.remove_prefix(3);
    }
    out.assign(input);
    return true;
  }
  if (encoding == 1 || encoding == 5 || encoding == 12 || encoding == 30) {
    out.reserve(input.size());
    for (const char ch : input) {
      appendUtf8CodePoint(out, static_cast<unsigned char>(ch));
    }
    return true;
  }
  if (encoding == 10 || encoding == 0x94000100ULL ||
      encoding == 0x90000100ULL) {
    bool bigEndian = encoding == 0x90000100ULL;
    if (input.size() >= 2) {
      const auto first = static_cast<unsigned char>(input[0]);
      const auto second = static_cast<unsigned char>(input[1]);
      if (first == 0xFF && second == 0xFE) {
        bigEndian = false;
        input.remove_prefix(2);
      } else if (first == 0xFE && second == 0xFF) {
        bigEndian = true;
        input.remove_prefix(2);
      }
    }
    if ((input.size() & 1U) != 0) return false;
    std::vector<uint8_t> littleEndian(input.size());
    for (size_t index = 0; index + 1 < input.size(); index += 2) {
      const auto first = static_cast<unsigned char>(input[index]);
      const auto second = static_cast<unsigned char>(input[index + 1]);
      littleEndian[index] = bigEndian ? second : first;
      littleEndian[index + 1] = bigEndian ? first : second;
    }
    out = utf16LeToUtf8(littleEndian.data(), littleEndian.size() / 2U);
    return true;
  }
  if (encoding == 0x98000100ULL || encoding == 0x9c000100ULL) {
    const bool bigEndian = encoding == 0x98000100ULL;
    if ((input.size() & 3U) != 0) return false;
    for (size_t index = 0; index + 3 < input.size(); index += 4) {
      const auto b0 = static_cast<unsigned char>(input[index]);
      const auto b1 = static_cast<unsigned char>(input[index + 1]);
      const auto b2 = static_cast<unsigned char>(input[index + 2]);
      const auto b3 = static_cast<unsigned char>(input[index + 3]);
      const uint32_t codePoint = bigEndian
          ? (static_cast<uint32_t>(b0) << 24) |
                (static_cast<uint32_t>(b1) << 16) |
                (static_cast<uint32_t>(b2) << 8) | b3
          : (static_cast<uint32_t>(b3) << 24) |
                (static_cast<uint32_t>(b2) << 16) |
                (static_cast<uint32_t>(b1) << 8) | b0;
      appendUtf8CodePoint(out, codePoint <= 0x10ffffU ? codePoint : 0xfffdU);
    }
    return true;
  }
  return false;
}

std::vector<uint16_t> utf8ToUtf16Le(std::string_view text) {
    std::vector<uint16_t> result;
    size_t offset = 0;
    while (offset < text.size()) {
        const size_t start = offset;
        uint32_t codePoint = 0;
        (void)decodeUtf8CodePoint(text, offset, codePoint);
        if (offset <= start) {
            offset = start + 1;
            codePoint = static_cast<unsigned char>(text[start]);
        }
        if (codePoint <= 0xffff) {
            result.push_back(static_cast<uint16_t>(codePoint));
        } else if (codePoint <= 0x10ffff) {
            const uint32_t adjusted = codePoint - 0x10000;
            result.push_back(static_cast<uint16_t>(0xd800 + (adjusted >> 10)));
            result.push_back(static_cast<uint16_t>(0xdc00 + (adjusted & 0x3ff)));
        } else {
            result.push_back(0xfffd);
        }
    }
    return result;
}

size_t utf16OffsetForUtf8ByteOffset(std::string_view text, size_t byteOffset) {
    size_t units = 0;
    size_t byte = 0;
    while (byte < byteOffset && byte < text.size()) {
        const size_t start = byte;
        uint32_t codePoint = 0;
        (void)decodeUtf8CodePoint(text, byte, codePoint);
        if (byte <= start) byte = start + 1;
        if (byte > byteOffset) break;
        units += codePoint > 0xffff ? 2U : 1U;
    }
    return units;
}

size_t utf8ByteOffsetForUtf16Offset(std::string_view text,
                                    size_t utf16Offset, bool& exact) {
    size_t byte = 0;
    size_t units = 0;
    while (byte < text.size() && units < utf16Offset) {
        const size_t start = byte;
        uint32_t codePoint = 0;
        (void)decodeUtf8CodePoint(text, byte, codePoint);
        if (byte <= start) byte = start + 1;
        const size_t width = codePoint > 0xffff ? 2U : 1U;
        if (units + width > utf16Offset) {
            exact = false;
            return start;
        }
        units += width;
    }
    exact = units == utf16Offset;
    return byte;
}

bool foundationRegexRangeBytes(std::string_view text, uint64_t location,
                               uint64_t length, size_t& startByte,
                               size_t& endByte) {
    const uint64_t totalUnits =
        utf16OffsetForUtf8ByteOffset(text, text.size());
    if (location > totalUnits) return false;
    const uint64_t endUnits =
        length > totalUnits - location ? totalUnits : location + length;
    bool startExact = false;
    bool endExact = false;
    startByte = utf8ByteOffsetForUtf16Offset(
        text, static_cast<size_t>(location), startExact);
    endByte = utf8ByteOffsetForUtf16Offset(
        text, static_cast<size_t>(endUnits), endExact);
    return startByte <= endByte && startByte <= text.size() &&
           endByte <= text.size();
}

std::optional<std::regex> compileFoundationRegex(std::string pattern,
                                                 uint64_t options) {
    std::regex_constants::syntax_option_type flags =
        std::regex_constants::ECMAScript;
    if ((options & 1U) != 0) flags |= std::regex_constants::icase;
    if ((options & 2U) != 0) {
        // AllowCommentsAndWhitespace: strip unescaped whitespace outside
        // character classes and # line comments.
        std::string cleaned;
        bool inClass = false;
        bool escaped = false;
        for (size_t index = 0; index < pattern.size(); ++index) {
            const char c = pattern[index];
            if (escaped) {
                cleaned.push_back(c);
                escaped = false;
                continue;
            }
            if (c == '\\') {
                cleaned.push_back(c);
                escaped = true;
                continue;
            }
            if (c == '[') inClass = true;
            else if (c == ']' && inClass) inClass = false;
            if (!inClass && c == '#') {
                while (index < pattern.size() && pattern[index] != '\n')
                    ++index;
                continue;
            }
            if (!inClass && (c == ' ' || c == '\t' || c == '\r' ||
                             c == '\n')) {
                continue;
            }
            cleaned.push_back(c);
        }
        pattern.swap(cleaned);
    }
    if ((options & 4U) != 0) {
        std::string escaped;
        escaped.reserve(pattern.size() * 2);
        for (const char c : pattern) {
            if (std::strchr(".^$*+?()[]{}|\\", c) != nullptr) {
                escaped.push_back('\\');
            }
            escaped.push_back(c);
        }
        pattern.swap(escaped);
    }
    if ((options & 8U) != 0) {
        std::string rewritten;
        rewritten.reserve(pattern.size());
        bool inClass = false;
        bool escaped = false;
        for (const char c : pattern) {
            if (escaped) {
                rewritten.push_back(c);
                escaped = false;
                continue;
            }
            if (c == '\\') {
                rewritten.push_back(c);
                escaped = true;
                continue;
            }
            if (c == '[') inClass = true;
            else if (c == ']' && inClass) inClass = false;
            if (c == '.' && !inClass) {
                rewritten += "[\\s\\S]";
            } else {
                rewritten.push_back(c);
            }
        }
        pattern.swap(rewritten);
    }
    try {
        return std::regex(pattern, flags);
    } catch (const std::regex_error&) {
        return std::nullopt;
    }
}

std::vector<std::vector<std::pair<uint64_t, uint64_t>>>
collectFoundationRegexMatches(const std::regex& regex, std::string_view text,
                              uint64_t location, uint64_t length,
                              size_t limit) {
    std::vector<std::vector<std::pair<uint64_t, uint64_t>>> results;
    size_t startByte = 0;
    size_t endByte = 0;
    if (!foundationRegexRangeBytes(text, location, length, startByte,
                                   endByte)) {
        return results;
    }
    const char* begin = text.data();
    try {
        std::cregex_iterator iter(begin + startByte, begin + endByte, regex);
        const std::cregex_iterator end;
        while (iter != end && results.size() < limit) {
            const auto& match = *iter;
            std::vector<std::pair<uint64_t, uint64_t>> ranges;
            ranges.reserve(match.size());
            for (size_t index = 0; index < match.size(); ++index) {
                if (!match[index].matched) {
                    ranges.emplace_back(kNSNotFound, uint64_t{0});
                    continue;
                }
                const size_t groupStart =
                    static_cast<size_t>(match[index].first - begin);
                const size_t groupEnd =
                    static_cast<size_t>(match[index].second - begin);
                const uint64_t groupLocation =
                    utf16OffsetForUtf8ByteOffset(text, groupStart);
                const uint64_t groupLength =
                    utf16OffsetForUtf8ByteOffset(text, groupEnd) -
                    groupLocation;
                ranges.emplace_back(groupLocation, groupLength);
            }
            results.push_back(std::move(ranges));
            ++iter;
        }
    } catch (const std::regex_error&) {
        results.clear();
    }
    return results;
}

std::string percentEncodeString(std::string_view text, const ObjectPayload& set) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(text.size());
    size_t offset = 0;
    while (offset < text.size()) {
        const size_t start = offset;
        uint32_t codePoint = 0;
        (void)decodeUtf8CodePoint(text, offset, codePoint);
        if (offset <= start) offset = start + 1;
        if (characterSetContains(set, codePoint)) {
            result.append(text.substr(start, offset - start));
        } else {
            for (size_t index = start; index < offset; ++index) {
                const auto byte = static_cast<unsigned char>(text[index]);
                result.push_back('%');
                result.push_back(kHex[byte >> 4]);
                result.push_back(kHex[byte & 0x0f]);
            }
        }
    }
    return result;
}

std::optional<std::string> percentDecodeString(std::string_view text) {
    auto hexValue = [](char ch) -> int {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    };
    std::string result;
    result.reserve(text.size());
    for (size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '%') {
            if (index + 2 >= text.size()) return std::nullopt;
            const int high = hexValue(text[index + 1]);
            const int low = hexValue(text[index + 2]);
            if (high < 0 || low < 0) return std::nullopt;
            result.push_back(static_cast<char>((high << 4) | low));
            index += 2;
        } else {
            result.push_back(text[index]);
        }
    }
    return result;
}

uint64_t createArray(std::vector<uint64_t> values, bool mutableArray = false) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(
        mutableArray ? state().nsMutableArrayClass : state().nsArrayClass);
    if (object == nullptr) return 0;

    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::Array;
    payload.values = std::move(values);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createSet(std::vector<uint64_t> values, bool mutableSet = false,
                   bool orderedSet = false, bool countedSet = false,
                   const exec::AArch64GuestServiceCallFrame* frame = nullptr) {
    if (!ensureClasses()) return 0;
    void* collectionClass = countedSet
        ? state().nsCountedSetClass
        : (orderedSet
            ? (mutableSet ? state().nsMutableOrderedSetClass
                          : state().nsOrderedSetClass)
            : (mutableSet ? state().nsMutableSetClass : state().nsSetClass));
    void* object = objc::createWindowsHostObject(collectionClass);
    if (object == nullptr) return 0;

    const uint64_t token = reinterpret_cast<uint64_t>(object);
    if (!countedSet && frame != nullptr) {
        std::vector<uint64_t> unique;
        unique.reserve(values.size());
        for (const uint64_t value : values) {
            bool present = false;
            for (const uint64_t existing : unique) {
                if (existing == value ||
                    foundationObjectsEqual(*frame, existing, value)) {
                    present = true;
                    break;
                }
            }
            if (!present) unique.push_back(value);
        }
        values = std::move(unique);
    }
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::Set;
    if (countedSet) {
        payload.countedSet = true;
        for (const uint64_t value : values) {
            if (auto found = payload.objectCounts.find(value);
                found != payload.objectCounts.end()) {
                ++found->second;
            } else {
                payload.objectCounts.emplace(value, 1);
                payload.values.push_back(value);
            }
        }
    } else {
        payload.values = std::move(values);
    }
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createIndexSet(std::vector<uint64_t> values = {},
                        bool mutableIndexSet = true) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(
        mutableIndexSet ? state().nsMutableIndexSetClass
                        : state().nsIndexSetClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::IndexSet;
    payload.values = std::move(values);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createDictionary(std::unordered_map<std::string, uint64_t> values,
                          bool mutableDictionary = false) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(
        mutableDictionary ? state().nsMutableDictionaryClass : state().nsDictionaryClass);
    if (object == nullptr) return 0;

    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::Dictionary;
    payload.keyedValues = std::move(values);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createMapTable() {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsMapTableClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::MapTable;
    state().objects.emplace(token, std::move(payload));
    state().mapTables.emplace(token, MapTableState{});
    return token;
}

uint64_t createBundleObject(std::string path) {
    if (!ensureClasses()) return 0;
    path = normalizeFoundationPath(std::move(path));
    {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().bundlesByPath.find(path);
            found != state().bundlesByPath.end()) {
            return found->second;
        }
    }
    void* object = objc::createWindowsHostObject(state().nsBundleClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    const auto [entry, inserted] = state().bundlesByPath.emplace(path, token);
    if (!inserted) return entry->second;
    ObjectPayload payload;
    payload.kind = ObjectKind::Bundle;
    payload.text = std::move(path);
    payload.valid = false;
    state().objects.emplace(token, std::move(payload));
    return token;
}

std::string bundlePathForImagePath(const std::string& imagePath) {
    const std::string normalized = normalizeFoundationPath(imagePath);
    constexpr std::string_view suffixes[] = {".framework", ".bundle", ".xpc",
                                             ".app"};
    size_t best = std::string::npos;
    size_t bestEnd = 0;
    for (const auto suffix : suffixes) {
        const size_t position = normalized.rfind(suffix);
        if (position != std::string::npos && position + suffix.size() > bestEnd) {
            best = position;
            bestEnd = position + suffix.size();
        }
    }
    if (best == std::string::npos) return normalized;
    return normalized.substr(0, bestEnd);
}

std::filesystem::path foundationBundleResourceDirectory(
    const std::string& bundlePath) {
    const std::filesystem::path root(hostPathForFoundationPath(bundlePath));
    std::error_code error;
    const auto isDirectory = [&](const std::filesystem::path& candidate) {
        error.clear();
        return std::filesystem::is_directory(candidate, error);
    };
    const std::filesystem::path contentsResources =
        root / "Contents" / "Resources";
    if (isDirectory(contentsResources)) return contentsResources;
    const std::filesystem::path directResources = root / "Resources";
    if (isDirectory(directResources)) return directResources;
    const std::filesystem::path currentResources =
        root / "Versions" / "Current" / "Resources";
    if (isDirectory(currentResources)) return currentResources;
    // Xcode fixtures extracted on Windows can contain framework version
    // symlinks that the host filesystem does not traverse reliably; scan the
    // version directories directly before giving up.
    const std::filesystem::path versions = root / "Versions";
    if (isDirectory(versions)) {
        error.clear();
        std::filesystem::directory_iterator iterator(versions, error);
        if (!error) {
            for (const auto end = std::filesystem::directory_iterator();
                 iterator != end; iterator.increment(error)) {
                if (error) break;
                const auto candidate = iterator->path() / "Resources";
                if (isDirectory(candidate)) return candidate;
            }
        }
    }
    return directResources;
}

std::filesystem::path foundationBundleExecutablePath(
    const std::string& bundlePath) {
    const std::filesystem::path root(hostPathForFoundationPath(bundlePath));
    const std::string stem = root.filename().stem().string();
    std::error_code error;
    const auto isFile = [&](const std::filesystem::path& candidate) {
        error.clear();
        return std::filesystem::is_regular_file(candidate, error);
    };
    if (root.filename().extension() == ".framework") {
        const std::filesystem::path versions = root / "Versions";
        if (std::filesystem::is_directory(versions, error)) {
            error.clear();
            std::filesystem::directory_iterator iterator(versions, error);
            if (!error) {
                for (const auto end = std::filesystem::directory_iterator();
                     iterator != end; iterator.increment(error)) {
                    if (error) break;
                    const std::filesystem::path candidate =
                        iterator->path() / stem;
                    if (isFile(candidate)) return candidate;
                }
            }
        }
        const std::filesystem::path direct = root / stem;
        if (isFile(direct)) return direct;
    }
    const std::filesystem::path macos =
        root / "Contents" / "MacOS" / stem;
    if (isFile(macos)) return macos;
    const std::filesystem::path direct = root / stem;
    if (isFile(direct)) return direct;
    return macos;
}

std::filesystem::path foundationBundleInfoPlistPath(
    const std::string& bundlePath) {
    const std::filesystem::path root(hostPathForFoundationPath(bundlePath));
    std::error_code error;
    const std::filesystem::path contentsInfo = root / "Contents" / "Info.plist";
    if (std::filesystem::exists(contentsInfo, error)) return contentsInfo;
    const std::filesystem::path resources =
        foundationBundleResourceDirectory(bundlePath);
    const std::filesystem::path resourcesInfo = resources / "Info.plist";
    if (std::filesystem::exists(resourcesInfo, error)) return resourcesInfo;
    const std::filesystem::path directInfo = root / "Info.plist";
    if (std::filesystem::exists(directInfo, error)) return directInfo;
    return contentsInfo;
}

uint64_t createURLObject(std::string path) {
    if (!ensureClasses()) return 0;
    path = normalizeFoundationPath(std::move(path));
    void* object = objc::createWindowsHostObject(state().nsURLClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::URL;
    payload.text = std::move(path);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createNumberObject(std::string text) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsNumberClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    ObjectPayload payload;
    payload.kind = ObjectKind::Number;
    payload.text = std::move(text);
    state().objects.emplace(token, std::move(payload));
    return token;
}

size_t foundationValueTypeSize(std::string_view type) {
    if (type.empty()) return 0;
    if (type == "{_NSRange=QQ}" || type == "{_NSRange=II}" ||
        type == "{CGPoint=dd}" || type == "{CGSize=dd}") {
        return 16;
    }
    if (type == "{CGRect={CGPoint=dd}{CGSize=dd}}" ||
        type.starts_with("{CGRect")) {
        return 32;
    }
    switch (type.front()) {
        case 'c': case 'C': case 'B': return 1;
        case 's': case 'S': return 2;
        case 'i': case 'I': case 'f': return 4;
        case '@': case '#': case ':': case '^': case '*':
        case 'l': case 'L': case 'q': case 'Q': case 'd': return 8;
        default: return 0;
    }
}

uint64_t createValueObject(uint64_t pointer, std::string type,
                           std::string bytes = {}) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsValueClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Value;
    payload.valueType = std::move(type);
    if (bytes.empty()) {
        payload.pointerValue = pointer;
        payload.valueBytes.resize(sizeof(pointer));
        std::memcpy(payload.valueBytes.data(), &pointer, sizeof(pointer));
    } else {
        payload.valueBytes = std::move(bytes);
        if (payload.valueBytes.size() >= sizeof(pointer)) {
            std::memcpy(&payload.pointerValue, payload.valueBytes.data(),
                        sizeof(pointer));
        }
    }
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createRegularExpressionObject(std::string pattern,
                                       uint64_t options) {
    if (!ensureClasses()) return 0;
    void* object =
        objc::createWindowsHostObject(state().nsRegularExpressionClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::RegularExpression;
    payload.text = std::move(pattern);
    payload.regexOptions = options;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createTextCheckingResultObject(
    std::vector<std::pair<uint64_t, uint64_t>> ranges) {
    if (!ensureClasses()) return 0;
    void* object =
        objc::createWindowsHostObject(state().nsTextCheckingResultClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::TextCheckingResult;
    payload.matchRanges = std::move(ranges);
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createEnumeratorObject(std::vector<uint64_t> values) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsEnumeratorClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Enumerator;
    payload.values = std::move(values);
    payload.integerValue = 0;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

double currentUnixTimeSeconds() {
    return std::chrono::duration<double>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

uint64_t createDateObject(double unixSeconds) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsDateClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Date;
    payload.scalarValue = unixSeconds;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createRunLoopObject() {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsRunLoopClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::RunLoop;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t runLoopObject(bool main) {
    (void)main;
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().mainRunLoop != 0) {
            state().currentRunLoop = state().mainRunLoop;
            return state().mainRunLoop;
        }
    }
    const uint64_t token = createRunLoopObject();
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().mainRunLoop == 0) state().mainRunLoop = token;
    state().currentRunLoop = state().mainRunLoop;
    return state().mainRunLoop;
}

uint64_t createTimerObject(double timeInterval, bool repeats, uint64_t target,
                           uint64_t selector, uint64_t userInfo,
                           uint64_t block = 0) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsTimerClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Timer;
    payload.scalarValue = timeInterval;
    payload.timeInterval = timeInterval;
    payload.fireDate =
        currentUnixTimeSeconds() + (timeInterval < 0.0 ? 0.0 : timeInterval);
    payload.repeats = repeats;
    payload.valid = true;
    payload.targetToken = target;
    payload.selectorToken = selector;
    payload.userInfoToken = userInfo;
    payload.blockToken = block;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    state().runLoopTimers.push_back(token);
    return token;
}

core::Status fireTimerToken(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t timerToken) {
    bool valid = false;
    bool repeats = false;
    uint64_t block = 0;
    uint64_t target = 0;
    uint64_t selector = 0;
    double interval = 0.0;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(timerToken);
        if (found == state().objects.end() ||
            found->second.kind != ObjectKind::Timer) {
            return core::Status::ok();
        }
        auto& payload = found->second;
        if (!payload.valid) return core::Status::ok();
        valid = true;
        repeats = payload.repeats;
        block = payload.blockToken;
        target = payload.targetToken;
        selector = payload.selectorToken;
        interval = payload.timeInterval;
        if (repeats) {
            payload.fireDate = currentUnixTimeSeconds() +
                (interval < 0.0 ? 0.0 : interval);
        } else {
            payload.valid = false;
            auto& timers = state().runLoopTimers;
            timers.erase(std::remove(timers.begin(), timers.end(), timerToken),
                         timers.end());
        }
    }
    if (!valid) return core::Status::ok();
    uint64_t ignored = 0;
    if (block != 0) {
        std::array<uint64_t, 8> userArguments{};
        userArguments[0] = timerToken;
        return invokeFoundationGuestBlock(frame, block, userArguments, 1,
                                          ignored);
    }
    if (target != 0 && selector != 0) {
        std::array<uint64_t, 8> extraArguments{};
        extraArguments[0] = timerToken;
        return invokeFoundationGuestSelector(
            frame, target, selector, extraArguments, 1, ignored);
    }
    return core::Status::ok();
}

std::string normalizeLocaleIdentifier(std::string identifier) {
    if (identifier.empty()) identifier = "en_US";
    std::replace(identifier.begin(), identifier.end(), '-', '_');
    return identifier;
}

uint64_t createLocaleObject(std::string identifier = "en_US") {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsLocaleClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Locale;
    payload.text = normalizeLocaleIdentifier(std::move(identifier));
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t currentLocaleSingleton() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().currentLocaleToken != 0) return state().currentLocaleToken;
    }
    const uint64_t token = createLocaleObject("en_US");
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().currentLocaleToken == 0) state().currentLocaleToken = token;
    return state().currentLocaleToken;
}

uint64_t createDateFormatterObject(bool iso8601) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(
        iso8601 ? state().nsISO8601DateFormatterClass
                : state().nsDateFormatterClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = iso8601 ? ObjectKind::ISO8601DateFormatter
                           : ObjectKind::DateFormatter;
    payload.text = iso8601 ? "yyyy-MM-dd'T'HH:mm:ssZ"
                           : "yyyy-MM-dd HH:mm:ss";
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createFileHandleObject(std::string path, bool writable,
                                int64_t fileDescriptor = -1) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsFileHandleClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::FileHandle;
    payload.text = normalizeFoundationPath(std::move(path));
    payload.writable = writable;
    payload.fileDescriptor = fileDescriptor;
    payload.valid = true;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t nullObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().nullObjectToken != 0) return state().nullObjectToken;
    }
    void* object = objc::createWindowsHostObject(state().nsNullClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::Null;
    std::lock_guard lock(state().mutex);
    if (state().nullObjectToken == 0) {
        state().nullObjectToken = token;
        state().objects.emplace(token, std::move(payload));
        return token;
    }
    return state().nullObjectToken;
}

uint64_t createValueTransformerObject() {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(state().nsValueTransformerClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::ValueTransformer;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

std::vector<std::string> collectFoundationRelativePaths(
    const std::string& foundationPath) {
    std::vector<std::string> paths;
    if (foundationPath.empty()) return paths;
    const std::filesystem::path root(
        hostPathForFoundationPath(foundationPath));
    std::error_code error;
    if (!std::filesystem::is_directory(root, error) || error) return paths;
    std::filesystem::recursive_directory_iterator iterator(
        root, std::filesystem::directory_options::skip_permission_denied,
        error);
    const std::filesystem::recursive_directory_iterator end;
    if (error) return paths;
    while (iterator != end && paths.size() < (1U << 16)) {
        std::error_code relativeError;
        const auto relative =
            std::filesystem::relative(iterator->path(), root, relativeError);
        if (!relativeError && !relative.empty()) {
            paths.push_back(relative.generic_string());
        }
        iterator.increment(error);
        if (error) {
            error.clear();
            break;
        }
    }
    std::sort(paths.begin(), paths.end());
    return paths;
}

uint64_t createDirectoryEnumeratorObject(std::string rootPath,
                                         std::vector<std::string> relativePaths,
                                         bool urlMode) {
    if (!ensureClasses()) return 0;
    void* object = objc::createWindowsHostObject(
        state().nsDirectoryEnumeratorClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = ObjectKind::DirectoryEnumerator;
    payload.text = normalizeFoundationPath(std::move(rootPath));
    payload.stringValues = std::move(relativePaths);
    payload.integerValue = 0;
    payload.inverted = urlMode;
    payload.valid = true;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

uint64_t createFoundationObjectFromPlist(const core::PropertyListValue& value);

uint64_t createFoundationDictionaryFromPlist(
    const core::PropertyListValue::Dictionary& dictionary) {
    std::unordered_map<std::string, uint64_t> values;
    for (const auto& [key, item] : dictionary) {
        const uint64_t converted = createFoundationObjectFromPlist(item);
        if (converted == 0) return 0;
        values.insert_or_assign(key, converted);
    }
    return createDictionary(std::move(values));
}

uint64_t createFoundationObjectFromPlist(const core::PropertyListValue& value) {
    if (const auto* text = value.string()) return createString(*text);
    if (const auto* dictionary = value.dictionary())
        return createFoundationDictionaryFromPlist(*dictionary);
    if (const auto* array = value.array()) {
        std::vector<uint64_t> values;
        values.reserve(array->size());
        for (const auto& item : *array) {
            const uint64_t converted = createFoundationObjectFromPlist(item);
            if (converted == 0) return 0;
            values.push_back(converted);
        }
        return createArray(std::move(values));
    }
    if (const auto* boolean = std::get_if<bool>(&value.storage))
        return createNumberObject(*boolean ? "1" : "0");
    if (const auto* integer = std::get_if<std::int64_t>(&value.storage))
        return createNumberObject(std::to_string(*integer));
    if (const auto* real = std::get_if<double>(&value.storage))
        return createNumberObject(std::to_string(*real));
    if (const auto* data = std::get_if<core::PropertyListValue::Data>(&value.storage))
        return createDataObject(data->empty()
            ? std::string()
            : std::string(reinterpret_cast<const char*>(data->data()), data->size()));
    if (const auto* date = std::get_if<core::PropertyListDate>(&value.storage))
        return createDateObject(978307200.0 + date->secondsSince2001);
    if (const auto* uid = std::get_if<core::PropertyListUid>(&value.storage))
        return createNumberObject(std::to_string(uid->value));
    return 0;
}

std::string foundationObjectPath(uint64_t token) {
    {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(token);
            found != state().objects.end()) {
            if (found->second.kind == ObjectKind::URL ||
                found->second.kind == ObjectKind::Bundle ||
                found->second.kind == ObjectKind::String) {
                std::string text = found->second.text;
                if (text.starts_with("file://")) text.erase(0, 7);
                return text;
            }
        }
    }
    return {};
}

std::string resolveFoundationFileURLPath(std::string path,
                                         uint64_t relativeURLToken) {
    const bool absolute = !path.empty() &&
        (path.front() == '/' || path.front() == '\\' ||
         (path.size() >= 3 &&
          ((path[0] >= 'A' && path[0] <= 'Z') ||
           (path[0] >= 'a' && path[0] <= 'z')) &&
          path[1] == ':' &&
          (path[2] == '/' || path[2] == '\\')));
    if (!absolute && relativeURLToken != 0) {
        const std::string base = foundationObjectPath(relativeURLToken);
        if (!base.empty()) {
            std::filesystem::path combined(
                hostPathForFoundationPath(base));
            combined /= hostPathForFoundationPath(path);
            path = combined.generic_string();
        }
    }
    return normalizeFoundationPath(std::move(path));
}

std::string foundationPathArgument(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t token) {
    std::string path = foundationObjectPath(token);
    if (path.empty() && token != 0) {
        uint64_t hostClass = 0;
        if (state().nsURLClass != nullptr &&
            objc::windowsHostObjectClass(token, hostClass) &&
            isFoundationClassOrSubclass(
                hostClass, reinterpret_cast<uint64_t>(state().nsURLClass))) {
            std::string guestPath;
            if (foundationTextForGuestStringObject(frame, token, guestPath)) {
                path = normalizeFoundationPath(std::move(guestPath));
            }
        }
    }
    if (path.empty() && token != 0) {
        std::string text;
        if (win32FoundationStringValue(frame, token, text)) {
            if (text.starts_with("file://")) text.erase(0, 7);
            path = normalizeFoundationPath(std::move(text));
        }
    }
    if (path.empty() && token != 0) {
        std::string guestPath;
        if (foundationTextForGuestStringObject(frame, token, guestPath)) {
            path = normalizeFoundationPath(std::move(guestPath));
        }
    }
    return path;
}

bool parseFoundationPropertyListData(std::string_view bytes,
                                     core::PropertyListValue& output,
                                     std::int64_t& format);

uint64_t readFoundationPlistObject(const std::string& path,
                                   bool requireDictionary) {
    std::ifstream stream(std::filesystem::u8path(hostPathForFoundationPath(path)),
                         std::ios::binary);
    if (!stream) return 0;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
    if (bytes.empty()) return 0;
    core::PropertyListValue parsed;
    std::int64_t format = 0;
    if (!parseFoundationPropertyListData(
            std::string_view(reinterpret_cast<const char*>(bytes.data()),
                             bytes.size()),
            parsed, format)) {
        return 0;
    }
    if (requireDictionary && parsed.dictionary() == nullptr) return 0;
    return createFoundationObjectFromPlist(parsed);
}

uint64_t readFoundationPlistDictionaryValue(const std::string& path,
                                            std::string_view key) {
    std::ifstream stream(std::filesystem::u8path(hostPathForFoundationPath(path)),
                         std::ios::binary);
    if (!stream) return 0;
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
    if (bytes.empty()) return 0;
    core::PropertyListValue parsed;
    std::int64_t format = 0;
    if (!parseFoundationPropertyListData(
            std::string_view(reinterpret_cast<const char*>(bytes.data()),
                             bytes.size()),
            parsed, format)) {
        return 0;
    }
    const auto* dictionary = parsed.dictionary();
    if (dictionary == nullptr) return 0;
    const auto* value = core::propertyListValue(*dictionary, key);
    return value == nullptr ? 0 : createFoundationObjectFromPlist(*value);
}

bool xmlIsSpace(char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

bool xmlIsNameChar(char ch) {
    return std::isalnum(static_cast<unsigned char>(ch)) != 0 || ch == '_' ||
           ch == '-' || ch == '.' || ch == ':';
}

std::string_view trimXmlWhitespace(std::string_view text) {
    while (!text.empty() && xmlIsSpace(text.front())) text.remove_prefix(1);
    while (!text.empty() && xmlIsSpace(text.back())) text.remove_suffix(1);
    return text;
}

void appendXmlEscaped(std::string& out, std::string_view text) {
    for (const char ch : text) {
        switch (ch) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&apos;"; break;
            default: out.push_back(ch); break;
        }
    }
}

bool decodeXmlEntities(std::string_view raw, std::string& out) {
    out.clear();
    out.reserve(raw.size());
    size_t index = 0;
    while (index < raw.size()) {
        if (raw.size() - index >= 9 &&
            raw.substr(index, 9) == "<![CDATA[") {
            const size_t end = raw.find("]]>", index + 9);
            if (end == std::string_view::npos) return false;
            const std::string_view cdata =
                raw.substr(index + 9, end - index - 9);
            out.append(cdata.data(), cdata.size());
            index = end + 3;
            continue;
        }
        const char ch = raw[index];
        if (ch != '&') {
            out.push_back(ch);
            ++index;
            continue;
        }
        const size_t semicolon = raw.find(';', index + 1);
        if (semicolon == std::string_view::npos) {
            out.push_back('&');
            ++index;
            continue;
        }
        const std::string_view entity =
            raw.substr(index + 1, semicolon - index - 1);
        if (entity == "amp") {
            out.push_back('&');
        } else if (entity == "lt") {
            out.push_back('<');
        } else if (entity == "gt") {
            out.push_back('>');
        } else if (entity == "quot") {
            out.push_back('"');
        } else if (entity == "apos") {
            out.push_back('\'');
        } else if (!entity.empty() && entity.front() == '#') {
            unsigned int codePoint = 0;
            bool ok = false;
            if (entity.size() > 2 &&
                (entity[1] == 'x' || entity[1] == 'X')) {
                const auto conversion = std::from_chars(
                    entity.data() + 2, entity.data() + entity.size(),
                    codePoint, 16);
                ok = conversion.ec == std::errc{} &&
                     conversion.ptr == entity.data() + entity.size();
            } else if (entity.size() > 1) {
                const auto conversion = std::from_chars(
                    entity.data() + 1, entity.data() + entity.size(),
                    codePoint, 10);
                ok = conversion.ec == std::errc{} &&
                     conversion.ptr == entity.data() + entity.size();
            }
            if (!ok || codePoint > 0x10ffffU) return false;
            appendUtf8CodePoint(out, codePoint);
        } else {
            out.push_back('&');
            out.append(entity.data(), entity.size());
            out.push_back(';');
        }
        index = semicolon + 1;
    }
    return true;
}

int base64Digit(char ch) {
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    if (ch == '+') return 62;
    if (ch == '/') return 63;
    return -1;
}

bool base64Decode(std::string_view text, std::vector<uint8_t>& out) {
    out.clear();
    uint32_t accumulator = 0;
    int bits = -8;
    for (const char ch : text) {
        if (xmlIsSpace(ch)) continue;
        if (ch == '=') break;
        const int digit = base64Digit(ch);
        if (digit < 0) return false;
        accumulator = (accumulator << 6) + static_cast<uint32_t>(digit);
        bits += 6;
        if (bits >= 0) {
            out.push_back(static_cast<uint8_t>(
                (accumulator >> bits) & 0xffU));
            bits -= 8;
        }
    }
    return true;
}

std::string base64Encode(std::string_view bytes) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((bytes.size() + 2U) / 3U) * 4U);
    for (size_t index = 0; index < bytes.size(); index += 3U) {
        const uint32_t first = static_cast<unsigned char>(bytes[index]);
        const uint32_t second = index + 1U < bytes.size()
            ? static_cast<unsigned char>(bytes[index + 1U]) : 0U;
        const uint32_t third = index + 2U < bytes.size()
            ? static_cast<unsigned char>(bytes[index + 2U]) : 0U;
        out.push_back(kTable[first >> 2]);
        out.push_back(kTable[((first & 0x03U) << 4) | (second >> 4)]);
        out.push_back(index + 1U < bytes.size()
            ? kTable[((second & 0x0fU) << 2) | (third >> 6)] : '=');
        out.push_back(index + 2U < bytes.size()
            ? kTable[third & 0x3fU] : '=');
    }
    return out;
}

int64_t daysFromCivil(int64_t year, unsigned month, unsigned day) {
    year -= month <= 2 ? 1 : 0;
    const int64_t era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yearOfEra =
        static_cast<unsigned>(year - era * 400);
    const int adjustedMonth =
        static_cast<int>(month) + (month > 2 ? -3 : 9);
    const unsigned dayOfYear =
        static_cast<unsigned>((153 * adjustedMonth + 2) / 5) + day - 1U;
    const unsigned dayOfEra =
        yearOfEra * 365U + yearOfEra / 4U - yearOfEra / 100U + dayOfYear;
    return era * 146097 + static_cast<int64_t>(dayOfEra) - 719468;
}

void civilFromDays(int64_t days, int64_t& year, unsigned& month,
                   unsigned& day) {
    days += 719468;
    const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const unsigned dayOfEra =
        static_cast<unsigned>(days - era * 146097);
    const unsigned yearOfEra =
        (dayOfEra - dayOfEra / 1460U + dayOfEra / 36524U -
         dayOfEra / 146096U) / 365U;
    year = static_cast<int64_t>(yearOfEra) + era * 400;
    const unsigned dayOfYear =
        dayOfEra - (365U * yearOfEra + yearOfEra / 4U - yearOfEra / 100U);
    const unsigned monthPrime = (5U * dayOfYear + 2U) / 153U;
    day = dayOfYear - (153U * monthPrime + 2U) / 5U + 1U;
    const int adjustedMonth =
        static_cast<int>(monthPrime) + (monthPrime < 10U ? 3 : -9);
    month = static_cast<unsigned>(adjustedMonth);
    year += month <= 2U ? 1 : 0;
}

bool parseIso8601DateSeconds(std::string_view text, double& unixSeconds) {
    text = trimXmlWhitespace(text);
    if (text.size() < 19) return false;
    auto digitAt = [&](size_t index) -> int {
        if (index >= text.size() || text[index] < '0' || text[index] > '9')
            return -1;
        return text[index] - '0';
    };
    auto twoDigits = [&](size_t index) -> int {
        const int high = digitAt(index);
        const int low = digitAt(index + 1);
        if (high < 0 || low < 0) return -1;
        return high * 10 + low;
    };
    int year = 0;
    for (size_t index = 0; index < 4; ++index) {
        const int digit = digitAt(index);
        if (digit < 0) return false;
        year = year * 10 + digit;
    }
    if (text[4] != '-' || text[7] != '-' ||
        (text[10] != 'T' && text[10] != 't' && text[10] != ' ') ||
        text[13] != ':' || text[16] != ':') return false;
    const int month = twoDigits(5);
    const int day = twoDigits(8);
    const int hour = twoDigits(11);
    const int minute = twoDigits(14);
    const int second = twoDigits(17);
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 ||
        hour > 23 || minute < 0 || minute > 59 || second < 0 ||
        second > 60) return false;
    size_t index = 19;
    double fraction = 0.0;
    if (index < text.size() && text[index] == '.') {
        ++index;
        double scale = 0.1;
        size_t digits = 0;
        while (index < text.size() && text[index] >= '0' &&
               text[index] <= '9') {
            fraction += static_cast<double>(text[index] - '0') * scale;
            scale *= 0.1;
            ++index;
            ++digits;
        }
        if (digits == 0) return false;
    }
    int64_t offsetSeconds = 0;
    if (index < text.size()) {
        const char zone = text[index];
        if (zone == 'Z' || zone == 'z') {
            ++index;
        } else if (zone == '+' || zone == '-') {
            const int sign = zone == '+' ? 1 : -1;
            ++index;
            const int offsetHour = twoDigits(index);
            if (offsetHour < 0) return false;
            index += 2;
            if (index < text.size() && text[index] == ':') ++index;
            const int offsetMinute = twoDigits(index);
            if (offsetMinute < 0 || offsetMinute > 59) return false;
            index += 2;
            offsetSeconds = static_cast<int64_t>(sign) *
                (static_cast<int64_t>(offsetHour) * 3600 +
                 static_cast<int64_t>(offsetMinute) * 60);
        } else {
            return false;
        }
    }
    if (index != text.size()) return false;
    const int64_t days = daysFromCivil(
        static_cast<int64_t>(year), static_cast<unsigned>(month),
        static_cast<unsigned>(day));
    const int64_t wholeSeconds =
        days * 86400 + static_cast<int64_t>(hour) * 3600 +
        static_cast<int64_t>(minute) * 60 + second - offsetSeconds;
    unixSeconds = static_cast<double>(wholeSeconds) + fraction;
    return true;
}

std::string formatIso8601DateSeconds(double unixSeconds) {
    double seconds = std::isfinite(unixSeconds) ? unixSeconds : 0.0;
    if (seconds < -62135596800.0 || seconds > 253402300799.0) seconds = 0.0;
    int64_t totalSeconds = static_cast<int64_t>(std::floor(seconds));
    int64_t days = totalSeconds / 86400;
    int64_t remainder = totalSeconds % 86400;
    if (remainder < 0) {
        remainder += 86400;
        --days;
    }
    int64_t year = 1970;
    unsigned month = 1;
    unsigned day = 1;
    civilFromDays(days, year, month, day);
    const unsigned hour = static_cast<unsigned>(remainder / 3600);
    const unsigned minute = static_cast<unsigned>((remainder % 3600) / 60);
    const unsigned second = static_cast<unsigned>(remainder % 60);
    char buffer[64]{};
    std::snprintf(buffer, sizeof(buffer), "%04lld-%02u-%02uT%02u:%02u:%02uZ",
                  static_cast<long long>(year), month, day, hour, minute,
                  second);
    return buffer;
}

std::string paddedDateNumber(int64_t value, int width) {
    char buffer[32]{};
    std::snprintf(buffer, sizeof(buffer), "%0*lld", width,
                  static_cast<long long>(value));
    return buffer;
}

std::string formatDateWithPattern(double unixSeconds,
                                  std::string_view pattern) {
    if (pattern.empty()) pattern = "yyyy-MM-dd HH:mm:ss";
    if (!std::isfinite(unixSeconds)) unixSeconds = 0.0;
    if (unixSeconds < -62135596800.0 || unixSeconds > 253402300799.0) {
        unixSeconds = 0.0;
    }
    const double wholeSeconds = std::floor(unixSeconds);
    const std::time_t seconds = static_cast<std::time_t>(wholeSeconds);
    std::tm tmValue{};
    if (const std::tm* converted = std::gmtime(&seconds)) tmValue = *converted;
    double fraction = unixSeconds - wholeSeconds;
    if (fraction < 0.0) fraction += 1.0;
    int milliseconds = static_cast<int>(fraction * 1000.0 + 0.5);
    if (milliseconds >= 1000) milliseconds = 999;
    const auto formatPart = [&](const char* format) {
        char buffer[64]{};
        const size_t count = std::strftime(buffer, sizeof(buffer), format,
                                           &tmValue);
        return std::string(buffer, count);
    };
    std::string result;
    size_t index = 0;
    while (index < pattern.size()) {
        const char ch = pattern[index];
        if (ch == '\'') {
            ++index;
            while (index < pattern.size()) {
                if (pattern[index] == '\'') {
                    if (index + 1 < pattern.size() &&
                        pattern[index + 1] == '\'') {
                        result.push_back('\'');
                        index += 2;
                        continue;
                    }
                    ++index;
                    break;
                }
                result.push_back(pattern[index++]);
            }
            continue;
        }
        if (std::isalpha(static_cast<unsigned char>(ch)) == 0) {
            result.push_back(ch);
            ++index;
            continue;
        }
        size_t end = index;
        while (end < pattern.size() && pattern[end] == ch) ++end;
        const size_t count = end - index;
        const int year = tmValue.tm_year + 1900;
        const int month = tmValue.tm_mon + 1;
        const int hour24 = tmValue.tm_hour;
        const int hour12 = hour24 % 12 == 0 ? 12 : hour24 % 12;
        switch (ch) {
            case 'y':
                result += count >= 4 ? paddedDateNumber(year, 4)
                                     : paddedDateNumber(year % 100, 2);
                break;
            case 'M':
                if (count >= 4) result += formatPart("%B");
                else if (count == 3) result += formatPart("%b");
                else if (count == 2) result += paddedDateNumber(month, 2);
                else result += std::to_string(month);
                break;
            case 'd':
                result += count >= 2 ? paddedDateNumber(tmValue.tm_mday, 2)
                                     : std::to_string(tmValue.tm_mday);
                break;
            case 'H':
                result += count >= 2 ? paddedDateNumber(hour24, 2)
                                     : std::to_string(hour24);
                break;
            case 'h':
                result += count >= 2 ? paddedDateNumber(hour12, 2)
                                     : std::to_string(hour12);
                break;
            case 'm':
                result += count >= 2 ? paddedDateNumber(tmValue.tm_min, 2)
                                     : std::to_string(tmValue.tm_min);
                break;
            case 's':
                result += count >= 2 ? paddedDateNumber(tmValue.tm_sec, 2)
                                     : std::to_string(tmValue.tm_sec);
                break;
            case 'S': {
                const std::string digits = paddedDateNumber(milliseconds, 3);
                size_t length = (std::min)(count, digits.size());
                result.append(digits, 0, length);
                while (length++ < count) result.push_back('0');
                break;
            }
            case 'a':
                result += tmValue.tm_hour < 12 ? "AM" : "PM";
                break;
            case 'E':
                result += count >= 4 ? formatPart("%A") : formatPart("%a");
                break;
            case 'Z':
                result += count >= 3 ? "+0000" : "Z";
                break;
            case 'z':
                result += "UTC";
                break;
            default:
                result.append(pattern.substr(index, count));
                break;
        }
        index = end;
    }
    return result;
}

bool parseDateStringCommon(std::string_view text, double& unixSeconds) {
    if (parseIso8601DateSeconds(text, unixSeconds)) return true;
    std::string value(text);
    while (!value.empty() &&
           std::isspace(static_cast<unsigned char>(value.front())) != 0) {
        value.erase(value.begin());
    }
    while (!value.empty() &&
           std::isspace(static_cast<unsigned char>(value.back())) != 0) {
        value.pop_back();
    }
    if (value.empty()) return false;
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    int consumed = 0;
    int fields = std::sscanf(value.c_str(), "%d-%d-%d %d:%d:%d%n", &year,
                             &month, &day, &hour, &minute, &second, &consumed);
    if (!(fields == 6 && consumed == static_cast<int>(value.size()))) {
        consumed = 0;
        fields = std::sscanf(value.c_str(), "%d/%d/%d %d:%d:%d%n", &year,
                             &month, &day, &hour, &minute, &second, &consumed);
    }
    if (!(fields == 6 && consumed == static_cast<int>(value.size()))) {
        hour = minute = second = 0;
        consumed = 0;
        fields = std::sscanf(value.c_str(), "%d-%d-%d%n", &year, &month,
                             &day, &consumed);
    }
    if (!(fields == 3 && consumed == static_cast<int>(value.size()))) {
        hour = minute = second = 0;
        consumed = 0;
        fields = std::sscanf(value.c_str(), "%d/%d/%d%n", &year, &month,
                             &day, &consumed);
    }
    if (!(fields == 3 && consumed == static_cast<int>(value.size()))) {
        return false;
    }
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 ||
        hour > 23 || minute < 0 || minute > 59 || second < 0 ||
        second > 59) {
        return false;
    }
    const int64_t days =
        daysFromCivil(year, static_cast<unsigned>(month),
                      static_cast<unsigned>(day));
    unixSeconds = static_cast<double>(
        days * 86400 + static_cast<int64_t>(hour) * 3600 +
        static_cast<int64_t>(minute) * 60 + second);
    return true;
}

struct XmlPlistParser {
    std::string_view input;
    size_t pos = 0;

    bool startsWith(std::string_view value) const {
        return pos <= input.size() && input.size() - pos >= value.size() &&
               input.substr(pos, value.size()) == value;
    }

    void skipWhitespace() {
        while (pos < input.size() && xmlIsSpace(input[pos])) ++pos;
    }

    bool skipMisc() {
        while (true) {
            skipWhitespace();
            if (startsWith("<!--")) {
                const size_t end = input.find("-->", pos + 4);
                if (end == std::string_view::npos) return false;
                pos = end + 3;
                continue;
            }
            if (startsWith("<?")) {
                const size_t end = input.find("?>", pos + 2);
                if (end == std::string_view::npos) return false;
                pos = end + 2;
                continue;
            }
            if (startsWith("<!")) {
                size_t cursor = pos + 2;
                char quote = 0;
                bool closed = false;
                while (cursor < input.size()) {
                    const char ch = input[cursor];
                    if (quote != 0) {
                        if (ch == quote) quote = 0;
                        ++cursor;
                        continue;
                    }
                    if (ch == '"' || ch == '\'') {
                        quote = ch;
                        ++cursor;
                        continue;
                    }
                    if (ch == '[') {
                        const size_t bracket = input.find(']', cursor + 1);
                        if (bracket == std::string_view::npos) return false;
                        cursor = bracket + 1;
                        continue;
                    }
                    if (ch == '>') {
                        ++cursor;
                        closed = true;
                        break;
                    }
                    ++cursor;
                }
                if (!closed) return false;
                pos = cursor;
                continue;
            }
            break;
        }
        return true;
    }

    bool parseOpenTag(std::string& name, bool& selfClosing, bool& closing) {
        if (pos >= input.size() || input[pos] != '<') return false;
        ++pos;
        closing = false;
        if (pos < input.size() && input[pos] == '/') {
            closing = true;
            ++pos;
        }
        const size_t nameStart = pos;
        while (pos < input.size() && xmlIsNameChar(input[pos])) ++pos;
        if (pos == nameStart) return false;
        name.assign(input.data() + nameStart, pos - nameStart);
        char quote = 0;
        char lastNonSpace = 0;
        while (pos < input.size()) {
            const char ch = input[pos];
            if (quote != 0) {
                if (ch == quote) quote = 0;
                ++pos;
                continue;
            }
            if (ch == '"' || ch == '\'') {
                quote = ch;
                lastNonSpace = ch;
                ++pos;
                continue;
            }
            if (ch == '>') {
                selfClosing = lastNonSpace == '/';
                ++pos;
                return true;
            }
            if (!xmlIsSpace(ch)) lastNonSpace = ch;
            ++pos;
        }
        return false;
    }

    bool consumeCloseTag(std::string_view expected) {
        if (!startsWith("</")) return false;
        std::string name;
        bool selfClosing = false;
        bool closing = false;
        if (!parseOpenTag(name, selfClosing, closing)) return false;
        return closing && !selfClosing && std::string_view(name) == expected;
    }

    bool readTextElement(std::string_view tag, bool selfClosing,
                         std::string& out) {
        if (selfClosing) {
            out.clear();
            return true;
        }
        const size_t contentStart = pos;
        size_t search = pos;
        while (true) {
            const size_t found = input.find("</", search);
            if (found == std::string_view::npos) return false;
            size_t cursor = found + 2;
            const size_t nameStart = cursor;
            while (cursor < input.size() && xmlIsNameChar(input[cursor]))
                ++cursor;
            if (input.substr(nameStart, cursor - nameStart) ==
                std::string_view(tag)) {
                while (cursor < input.size() && xmlIsSpace(input[cursor]))
                    ++cursor;
                if (cursor < input.size() && input[cursor] == '>') {
                    if (!decodeXmlEntities(
                            input.substr(contentStart, found - contentStart),
                            out)) return false;
                    pos = cursor + 1;
                    return true;
                }
            }
            search = found + 2;
        }
    }

    bool parseDictionary(core::PropertyListValue& out, bool selfClosing,
                         size_t depth) {
        out.storage = core::PropertyListValue::Dictionary{};
        auto& dictionary =
            std::get<core::PropertyListValue::Dictionary>(out.storage);
        if (selfClosing) return true;
        size_t entries = 0;
        while (true) {
            if (!skipMisc()) return false;
            if (startsWith("</")) return consumeCloseTag("dict");
            if (pos >= input.size() || input[pos] != '<') return false;
            std::string tag;
            bool keySelfClosing = false;
            bool keyClosing = false;
            if (!parseOpenTag(tag, keySelfClosing, keyClosing) ||
                keyClosing || tag != "key") return false;
            std::string key;
            if (!readTextElement("key", keySelfClosing, key)) return false;
            core::PropertyListValue item;
            if (!parseValue(item, depth + 1U)) return false;
            if (++entries > (1U << 20)) return false;
            dictionary.insert_or_assign(std::move(key), std::move(item));
        }
    }

    bool parseArray(core::PropertyListValue& out, bool selfClosing,
                    size_t depth) {
        out.storage = core::PropertyListValue::Array{};
        auto& array = std::get<core::PropertyListValue::Array>(out.storage);
        if (selfClosing) return true;
        size_t entries = 0;
        while (true) {
            if (!skipMisc()) return false;
            if (startsWith("</")) return consumeCloseTag("array");
            core::PropertyListValue item;
            if (!parseValue(item, depth + 1U)) return false;
            if (++entries > (1U << 20)) return false;
            array.push_back(std::move(item));
        }
    }

    bool parseValue(core::PropertyListValue& out, size_t depth) {
        if (depth > 128U) return false;
        if (!skipMisc()) return false;
        if (pos >= input.size() || input[pos] != '<' || startsWith("</"))
            return false;
        std::string tag;
        bool selfClosing = false;
        bool closing = false;
        if (!parseOpenTag(tag, selfClosing, closing) || closing) return false;
        if (tag == "dict") return parseDictionary(out, selfClosing, depth);
        if (tag == "array") return parseArray(out, selfClosing, depth);
        if (tag == "true" || tag == "false" || tag == "string" ||
            tag == "integer" || tag == "real" || tag == "data" ||
            tag == "date") {
            std::string text;
            if (!readTextElement(tag, selfClosing, text)) return false;
            if (tag == "true" || tag == "false") {
                const std::string_view trimmed = trimXmlWhitespace(text);
                if (!trimmed.empty() && trimmed != std::string_view(tag))
                    return false;
                out.storage = tag == "true";
                return true;
            }
            if (tag == "string") {
                out.storage = std::move(text);
                return true;
            }
            if (tag == "integer") {
                const std::string trimmed(
                    trimXmlWhitespace(text));
                if (trimmed.empty()) return false;
                char* end = nullptr;
                const long long value =
                    std::strtoll(trimmed.c_str(), &end, 0);
                if (end == trimmed.c_str() || *end != '\0') return false;
                out.storage = static_cast<std::int64_t>(value);
                return true;
            }
            if (tag == "real") {
                const std::string trimmed(
                    trimXmlWhitespace(text));
                if (trimmed.empty()) return false;
                char* end = nullptr;
                const double value = std::strtod(trimmed.c_str(), &end);
                if (end == trimmed.c_str() || *end != '\0') return false;
                out.storage = value;
                return true;
            }
            if (tag == "data") {
                std::vector<uint8_t> bytes;
                if (!base64Decode(text, bytes)) return false;
                out.storage = core::PropertyListValue::Data(std::move(bytes));
                return true;
            }
            // date
            double unixSeconds = 0.0;
            if (!parseIso8601DateSeconds(text, unixSeconds)) return false;
            out.storage =
                core::PropertyListDate{unixSeconds - 978307200.0};
            return true;
        }
        if (tag == "key") {
            std::string text;
            if (!readTextElement(tag, selfClosing, text)) return false;
            out.storage = std::move(text);
            return true;
        }
        return false;
    }
};

bool parseXmlPropertyList(std::string_view bytes,
                          core::PropertyListValue& output) {
    XmlPlistParser parser{bytes};
    if (bytes.size() >= 3 &&
        static_cast<unsigned char>(bytes[0]) == 0xef &&
        static_cast<unsigned char>(bytes[1]) == 0xbb &&
        static_cast<unsigned char>(bytes[2]) == 0xbf) {
        parser.pos = 3;
    }
    if (!parser.skipMisc()) return false;
    if (parser.startsWith("<plist")) {
        std::string tag;
        bool selfClosing = false;
        bool closing = false;
        if (!parser.parseOpenTag(tag, selfClosing, closing) || closing ||
            tag != "plist") return false;
        if (selfClosing) return false;
        if (!parser.parseValue(output, 0)) return false;
        if (!parser.skipMisc()) return false;
        if (!parser.consumeCloseTag("plist")) return false;
        return true;
    }
    return parser.parseValue(output, 0);
}

int openStepPlistHexDigit(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

class OpenStepPlistParser {
public:
    explicit OpenStepPlistParser(std::string_view input) : input_(input) {}

    bool parse(core::PropertyListValue& output) {
        skipTrivia();
        if (!parseValue(output, 0)) return false;
        skipTrivia();
        return position_ == input_.size();
    }

private:
    void skipTrivia() {
        while (position_ < input_.size()) {
            const char ch = input_[position_];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' ||
                ch == '\f' || ch == '\v') {
                ++position_;
                continue;
            }
            if (ch == '/' && position_ + 1 < input_.size()) {
                if (input_[position_ + 1] == '/') {
                    position_ += 2;
                    while (position_ < input_.size() &&
                           input_[position_] != '\n') {
                        ++position_;
                    }
                    continue;
                }
                if (input_[position_ + 1] == '*') {
                    position_ += 2;
                    while (position_ + 1 < input_.size() &&
                           !(input_[position_] == '*' &&
                             input_[position_ + 1] == '/')) {
                        ++position_;
                    }
                    if (position_ + 1 < input_.size()) position_ += 2;
                    continue;
                }
            }
            break;
        }
    }

    bool parseQuotedString(std::string& out) {
        const char quote = input_[position_++];
        while (position_ < input_.size()) {
            char ch = input_[position_++];
            if (ch == quote) return true;
            if (ch != '\\') {
                out.push_back(ch);
                continue;
            }
            if (position_ >= input_.size()) return false;
            const char escaped = input_[position_++];
            switch (escaped) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'a': out.push_back('\a'); break;
                case 'v': out.push_back('\v'); break;
                case '\n': break;
                case 'U':
                case 'u': {
                    uint32_t codePoint = 0;
                    if (position_ + 4 > input_.size()) return false;
                    for (int i = 0; i < 4; ++i) {
                        const int digit = openStepPlistHexDigit(input_[position_++]);
                        if (digit < 0) return false;
                        codePoint = (codePoint << 4) | static_cast<uint32_t>(digit);
                    }
                    appendUtf8CodePoint(out, codePoint);
                    break;
                }
                default:
                    if (escaped >= '0' && escaped <= '7') {
                        uint32_t value = static_cast<uint32_t>(escaped - '0');
                        for (int i = 0; i < 2 && position_ < input_.size() &&
                                        input_[position_] >= '0' &&
                                        input_[position_] <= '7'; ++i) {
                            value = (value << 3) |
                                static_cast<uint32_t>(input_[position_++] - '0');
                        }
                        out.push_back(static_cast<char>(value & 0xffU));
                    } else {
                        out.push_back(escaped);
                    }
                    break;
            }
        }
        return false;
    }

    bool parseStringToken(std::string& out, bool stopAtEquals) {
        skipTrivia();
        if (position_ >= input_.size()) return false;
        if (input_[position_] == '"' || input_[position_] == '\'') {
            return parseQuotedString(out);
        }
        const size_t start = position_;
        while (position_ < input_.size()) {
            const char ch = input_[position_];
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' ||
                ch == ',' || ch == ';' || ch == '=' || ch == '{' ||
                ch == '}' || ch == '(' || ch == ')' || ch == '<' ||
                ch == '>') {
                if (stopAtEquals && ch == '=') break;
                if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' ||
                    ch == '=' || ch == ';' || ch == '}' || ch == ')' ||
                    ch == ',') {
                    break;
                }
                break;
            }
            out.push_back(ch);
            ++position_;
        }
        return position_ > start;
    }

    bool parseValue(core::PropertyListValue& output, int depth) {
        if (depth > 128) return false;
        skipTrivia();
        if (position_ >= input_.size()) return false;
        const char ch = input_[position_];
        if (ch == '{') return parseDictionary(output, depth + 1);
        if (ch == '(') return parseArray(output, depth + 1);
        if (ch == '<') return parseData(output);
        std::string text;
        if (!parseStringToken(text, false)) return false;
        output.storage = std::move(text);
        return true;
    }

    bool parseDictionary(core::PropertyListValue& output, int depth) {
        ++position_;
        core::PropertyListValue::Dictionary dictionary;
        skipTrivia();
        while (position_ < input_.size() && input_[position_] != '}') {
            std::string key;
            if (!parseStringToken(key, true)) return false;
            skipTrivia();
            if (position_ >= input_.size() || input_[position_] != '=') {
                return false;
            }
            ++position_;
            core::PropertyListValue value;
            if (!parseValue(value, depth)) return false;
            dictionary.insert_or_assign(std::move(key), std::move(value));
            skipTrivia();
            if (position_ < input_.size() && input_[position_] == ';') {
                ++position_;
                skipTrivia();
            } else if (position_ < input_.size() &&
                       input_[position_] != '}') {
                return false;
            }
        }
        if (position_ >= input_.size() || input_[position_] != '}') {
            return false;
        }
        ++position_;
        output.storage = std::move(dictionary);
        return true;
    }

    bool parseArray(core::PropertyListValue& output, int depth) {
        ++position_;
        core::PropertyListValue::Array values;
        skipTrivia();
        while (position_ < input_.size() && input_[position_] != ')') {
            core::PropertyListValue value;
            if (!parseValue(value, depth)) return false;
            values.push_back(std::move(value));
            skipTrivia();
            if (position_ < input_.size() && input_[position_] == ',') {
                ++position_;
                skipTrivia();
            } else if (position_ < input_.size() &&
                       input_[position_] != ')') {
                return false;
            }
        }
        if (position_ >= input_.size() || input_[position_] != ')') {
            return false;
        }
        ++position_;
        output.storage = std::move(values);
        return true;
    }

    bool parseData(core::PropertyListValue& output) {
        ++position_;
        std::vector<uint8_t> bytes;
        int high = -1;
        bool closed = false;
        while (position_ < input_.size()) {
            const char ch = input_[position_++];
            if (ch == '>') {
                closed = true;
                break;
            }
            if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') continue;
            const int digit = openStepPlistHexDigit(ch);
            if (digit < 0) return false;
            if (high < 0) {
                high = digit;
            } else {
                bytes.push_back(static_cast<uint8_t>((high << 4) | digit));
                high = -1;
            }
        }
        if (!closed || high >= 0) return false;
        output.storage = std::move(bytes);
        return true;
    }

    std::string_view input_;
    size_t position_ = 0;
};

bool parseFoundationPropertyListData(std::string_view bytes,
                                     core::PropertyListValue& output,
                                     std::int64_t& format) {
    if (bytes.empty()) return false;
    if (bytes.size() >= 8 && bytes.substr(0, 8) == "bplist00") {
        const auto status = core::parseBinaryPropertyList(
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(bytes.data()),
                bytes.size()),
            output);
        if (!status) return false;
        format = 200;  // NSPropertyListBinaryFormat_v1_0
        return true;
    }
    if (parseXmlPropertyList(bytes, output)) {
        format = 100;  // NSPropertyListXMLFormat_v1_0
        return true;
    }
    OpenStepPlistParser parser(bytes);
    if (parser.parse(output)) {
        format = 1;  // NSPropertyListOpenStepFormat
        return true;
    }
    return false;
}

bool serializeXmlPlistValue(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t token,
    std::string& out, size_t depth) {
    if (depth > 128U) return false;
    ObjectPayload payload;
    bool found = false;
    {
        std::lock_guard lock(state().mutex);
        if (const auto entry = state().objects.find(token);
            entry != state().objects.end()) {
            payload = entry->second;
            found = true;
        }
    }
    if (!found) {
        std::string text;
        if (token != 0 && win32FoundationStringValue(frame, token, text)) {
            out += "<string>";
            appendXmlEscaped(out, text);
            out += "</string>";
            return true;
        }
        return false;
    }
    switch (payload.kind) {
        case ObjectKind::String:
            out += "<string>";
            appendXmlEscaped(out, payload.text);
            out += "</string>";
            return true;
        case ObjectKind::Number: {
            if (payload.text.empty()) return false;
            bool integer = true;
            size_t index = 0;
            if (payload.text.front() == '+' || payload.text.front() == '-')
                index = 1;
            if (index >= payload.text.size()) integer = false;
            for (; index < payload.text.size(); ++index) {
                if (payload.text[index] < '0' ||
                    payload.text[index] > '9') {
                    integer = false;
                    break;
                }
            }
            out += integer ? "<integer>" : "<real>";
            appendXmlEscaped(out, payload.text);
            out += integer ? "</integer>" : "</real>";
            return true;
        }
        case ObjectKind::Data:
            out += "<data>";
            out += base64Encode(payload.text);
            out += "</data>";
            return true;
        case ObjectKind::Date:
            out += "<date>";
            out += formatIso8601DateSeconds(payload.scalarValue);
            out += "</date>";
            return true;
        case ObjectKind::Array:
        case ObjectKind::Set:
            out += "<array>";
            for (const uint64_t value : payload.values) {
                if (!serializeXmlPlistValue(frame, value, out, depth + 1U))
                    return false;
            }
            out += "</array>";
            return true;
        case ObjectKind::Dictionary:
            out += "<dict>";
            for (const auto& [key, value] : payload.keyedValues) {
                out += "<key>";
                appendXmlEscaped(out, key);
                out += "</key>";
                if (!serializeXmlPlistValue(frame, value, out, depth + 1U))
                    return false;
            }
            out += "</dict>";
            return true;
        default:
            return false;
    }
}

bool serializeFoundationXmlPlist(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t token,
    std::string& out) {
    out.clear();
    if (token == 0) return false;
    out += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
           "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" "
           "\"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
           "<plist version=\"1.0\">\n";
    if (!serializeXmlPlistValue(frame, token, out, 0)) {
        out.clear();
        return false;
    }
    out += "\n</plist>\n";
    return true;
}

bool foundationObjectDescriptionText(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t object,
    std::string& out) {
    if (object == 0) return false;
    if (win32FoundationStringValue(frame, object, out)) return true;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(object);
        if (found != state().objects.end()) {
            const auto& payload = found->second;
            if (payload.kind == ObjectKind::Error) {
                out = "<NSError domain=" + payload.text + " code=" +
                      std::to_string(payload.integerValue) + ">";
                return true;
            }
            if (payload.kind == ObjectKind::Exception) {
                out = payload.valueBytes.empty()
                    ? payload.text
                    : payload.text + ": " + payload.valueBytes;
                return true;
            }
        }
    }
    // Guest objects rely on their own -description (Foundation's %@ contract).
    // Bound recursion so a faulty guest description cannot recurse forever.
    thread_local unsigned descriptionDepth = 0;
    if (descriptionDepth < 8) {
        ++descriptionDepth;
        struct DepthGuard {
            unsigned& depth;
            ~DepthGuard() { --depth; }
        } guard{descriptionDepth};
        const uint64_t selector = objc::internSelector("description");
        uint64_t descriptionToken = 0;
        const auto status = invokeFoundationGuestSelector(
            frame, object, selector, {}, 0, descriptionToken);
        if (status && descriptionToken != 0 && descriptionToken != object) {
            if (win32FoundationStringValue(frame, descriptionToken, out)) {
                return true;
            }
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(descriptionToken);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::String) {
                out = found->second.text;
                return true;
            }
        }
    }
    uint64_t classToken = 0;
    std::string className;
    if (objc::windowsHostObjectClass(object, classToken) &&
        objc::windowsRuntimeClassName(classToken, className)) {
        out = "<" + className + ">";
        return true;
    }
    return false;
}

template <typename ArgReader>
std::string formatFoundationString(
    const exec::AArch64GuestServiceCallFrame& frame,
    const std::string& format, ArgReader readNextArgument) {
    std::string result;
    size_t index = 0;
    while (index < format.size()) {
        const char ch = format[index++];
        if (ch != '%' || index >= format.size()) {
            result.push_back(ch);
            continue;
        }
        if (format[index] == '%') {
            result.push_back('%');
            ++index;
            continue;
        }
        const size_t specStart = index - 1;
        while (index < format.size() &&
               (std::strchr("-+ #0'", format[index]) != nullptr)) {
            ++index;
        }
        while (index < format.size() && format[index] >= '0' &&
               format[index] <= '9') {
            ++index;
        }
        if (index < format.size() && format[index] == '.') {
            ++index;
            while (index < format.size() && format[index] >= '0' &&
                   format[index] <= '9') {
                ++index;
            }
        }
        size_t lengthStart = index;
        while (index < format.size() &&
               (format[index] == 'h' || format[index] == 'l' ||
                format[index] == 'j' || format[index] == 'z' ||
                format[index] == 't' || format[index] == 'L')) {
            ++index;
        }
        const std::string length = format.substr(lengthStart, index - lengthStart);
        if (index >= format.size()) {
            result.append(format, specStart, std::string::npos);
            break;
        }
        const char conversion = format[index++];
        if (conversion == '@') {
            const uint64_t object = readNextArgument();
            std::string text;
            if (object == 0) {
                result += "(null)";
            } else if (foundationObjectDescriptionText(frame, object, text)) {
                result += text;
            } else {
                result += "(object)";
            }
            continue;
        }
        if (conversion == 's') {
            const uint64_t pointer = readNextArgument();
            std::string text;
            if (pointer != 0 &&
                readGuestCString(frame, pointer, text, "NSString format %s").ok()) {
                result += text;
            } else {
                result += "(null)";
            }
            continue;
        }
        if (conversion == 'c') {
            result.push_back(static_cast<char>(readNextArgument() & 0xffU));
            continue;
        }
        if (conversion == 'd' || conversion == 'i' || conversion == 'u' ||
            conversion == 'x' || conversion == 'X' || conversion == 'o') {
            const uint64_t value = readNextArgument();
            const bool isSigned = conversion == 'd' || conversion == 'i';
            const bool longLong = length == "ll" || length == "l" ||
                                  length == "z" || length == "j" ||
                                  length == "t";
            std::string spec = "%";
            spec.append(format, specStart + 1, lengthStart - specStart - 1);
            if (longLong) spec += "ll";
            spec.push_back(conversion);
            char buffer[128]{};
            if (isSigned) {
                const long long signedValue = longLong
                    ? static_cast<long long>(value)
                    : static_cast<long long>(static_cast<int32_t>(value));
                std::snprintf(buffer, sizeof(buffer), spec.c_str(), signedValue);
            } else {
                const unsigned long long unsignedValue = longLong
                    ? static_cast<unsigned long long>(value)
                    : static_cast<unsigned long long>(static_cast<uint32_t>(value));
                std::snprintf(buffer, sizeof(buffer), spec.c_str(), unsignedValue);
            }
            result += buffer;
            continue;
        }
        if (conversion == 'p') {
            char buffer[64]{};
            std::snprintf(buffer, sizeof(buffer), "0x%llx",
                          static_cast<unsigned long long>(readNextArgument()));
            result += buffer;
            continue;
        }
        if (conversion == 'f' || conversion == 'F' || conversion == 'e' ||
            conversion == 'E' || conversion == 'g' || conversion == 'G' ||
            conversion == 'a' || conversion == 'A') {
            const uint64_t bits = readNextArgument();
            double value = 0.0;
            std::memcpy(&value, &bits, sizeof(value));
            std::string spec = "%";
            spec.append(format, specStart + 1, lengthStart - specStart - 1);
            spec.push_back(conversion);
            char buffer[128]{};
            std::snprintf(buffer, sizeof(buffer), spec.c_str(), value);
            result += buffer;
            continue;
        }
        if (conversion == '@') continue;
        result.push_back('%');
        result.push_back(conversion);
    }
    return result;
}

std::string formatStringWithGuestArgumentList(
    const exec::AArch64GuestServiceCallFrame& frame,
    const std::string& format, uint64_t argumentList) {
    size_t slot = 0;
    return formatFoundationString(frame, format, [&]() {
        uint64_t value = 0;
        if (argumentList == 0 ||
            readableGuestBytes(frame, argumentList + slot * 8U, 8) == nullptr) {
            ++slot;
            return value;
        }
        const auto* bytes = readableGuestBytes(frame, argumentList + slot * 8U, 8);
        std::memcpy(&value, bytes, sizeof(value));
        ++slot;
        return value;
    });
}

std::string formatStringWithGuestStackArguments(
    const exec::AArch64GuestServiceCallFrame& frame,
    const std::string& format, uint64_t stackPointer) {
    size_t slot = 0;
    return formatFoundationString(frame, format, [&]() {
        uint64_t value = 0;
        const uint64_t address = stackPointer + slot * 8U;
        if (stackPointer != 0 &&
            readableGuestBytes(frame, address, 8) != nullptr) {
            const auto* bytes = readableGuestBytes(frame, address, 8);
            std::memcpy(&value, bytes, sizeof(value));
        }
        ++slot;
        return value;
    });
}

bool readFoundationStackSlot(
    const exec::AArch64GuestServiceCallFrame& frame, size_t index,
    uint64_t& value) {
    if (frame.stackPointer == 0) return false;
    const uint64_t address = frame.stackPointer + index * sizeof(uint64_t);
    const auto* bytes = readableGuestBytes(frame, address, sizeof(value));
    if (bytes == nullptr) return false;
    std::memcpy(&value, bytes, sizeof(value));
    return true;
}

std::vector<uint64_t> collectFoundationVariadicObjects(
    const exec::AArch64GuestServiceCallFrame& frame) {
    std::vector<uint64_t> values;
    const uint64_t first = frame.generalPurpose[2];
    if (first == 0) return values;
    values.push_back(first);
    for (size_t slot = 0; values.size() < (1U << 20); ++slot) {
        uint64_t next = 0;
        if (!readFoundationStackSlot(frame, slot, next) || next == 0) break;
        values.push_back(next);
    }
    return values;
}

std::unordered_map<std::string, uint64_t> collectFoundationDictionaryPairs(
    const exec::AArch64GuestServiceCallFrame& frame) {
    std::unordered_map<std::string, uint64_t> values;
    uint64_t objectToken = frame.generalPurpose[2];
    for (size_t slot = 0;
         objectToken != 0 && values.size() < (1U << 20); ++slot) {
        uint64_t keyToken = 0;
        if (!readFoundationStackSlot(frame, slot, keyToken) || keyToken == 0)
            break;
        std::string key;
        if (win32FoundationStringValue(frame, keyToken, key)) {
            values.insert_or_assign(std::move(key), objectToken);
        }
        uint64_t nextObject = 0;
        if (!readFoundationStackSlot(frame, ++slot, nextObject)) break;
        objectToken = nextObject;
    }
    return values;
}

std::optional<ObjectKind> classKind(uint64_t token) {
    if (!ensureClasses()) return std::nullopt;
    if (token == reinterpret_cast<uint64_t>(state().nsStringClass))
        return ObjectKind::String;
    if (token == reinterpret_cast<uint64_t>(state().nsArrayClass) ||
        token == reinterpret_cast<uint64_t>(state().nsMutableArrayClass))
        return ObjectKind::Array;
    if (token == reinterpret_cast<uint64_t>(state().nsSetClass) ||
        token == reinterpret_cast<uint64_t>(state().nsMutableSetClass) ||
        token == reinterpret_cast<uint64_t>(state().nsCountedSetClass) ||
        token == reinterpret_cast<uint64_t>(state().nsOrderedSetClass) ||
        token == reinterpret_cast<uint64_t>(state().nsMutableOrderedSetClass))
        return ObjectKind::Set;
    if (token == reinterpret_cast<uint64_t>(state().nsHashTableClass))
        return ObjectKind::HashTable;
    if (token == reinterpret_cast<uint64_t>(state().nsIndexSetClass) ||
        token == reinterpret_cast<uint64_t>(state().nsMutableIndexSetClass))
        return ObjectKind::IndexSet;
    if (token == reinterpret_cast<uint64_t>(state().nsDictionaryClass) ||
        token == reinterpret_cast<uint64_t>(state().nsMutableDictionaryClass))
        return ObjectKind::Dictionary;
    if (token == reinterpret_cast<uint64_t>(state().nsMapTableClass))
        return ObjectKind::MapTable;
    if (token == reinterpret_cast<uint64_t>(state().nsBundleClass))
        return ObjectKind::Bundle;
    if (token == reinterpret_cast<uint64_t>(state().nsURLClass))
        return ObjectKind::URL;
    if (token == reinterpret_cast<uint64_t>(state().nsValueClass))
        return ObjectKind::Value;
    if (token == reinterpret_cast<uint64_t>(state().nsNumberClass) ||
        token == reinterpret_cast<uint64_t>(state().nsDecimalNumberClass))
        return ObjectKind::Number;
    if (token == reinterpret_cast<uint64_t>(state().nsRegularExpressionClass))
        return ObjectKind::RegularExpression;
    if (token == reinterpret_cast<uint64_t>(state().nsTextCheckingResultClass))
        return ObjectKind::TextCheckingResult;
    if (token == reinterpret_cast<uint64_t>(state().nsEnumeratorClass))
        return ObjectKind::Enumerator;
    if (token == reinterpret_cast<uint64_t>(state().nsUserDefaultsClass))
        return ObjectKind::UserDefaults;
    if (token == reinterpret_cast<uint64_t>(state().nsProcessInfoClass))
        return ObjectKind::ProcessInfo;
    if (token == reinterpret_cast<uint64_t>(state().nsThreadClass))
        return ObjectKind::Thread;
    if (token == reinterpret_cast<uint64_t>(state().nsNotificationCenterClass))
        return ObjectKind::NotificationCenter;
    if (token == reinterpret_cast<uint64_t>(state().nsDateClass))
        return ObjectKind::Date;
    if (token == reinterpret_cast<uint64_t>(state().nsFileManagerClass))
        return ObjectKind::FileManager;
    if (token == reinterpret_cast<uint64_t>(state().nsCharacterSetClass) ||
        token == reinterpret_cast<uint64_t>(state().nsMutableCharacterSetClass))
        return ObjectKind::CharacterSet;
    if (token == reinterpret_cast<uint64_t>(state().nsDataClass) ||
        token == reinterpret_cast<uint64_t>(state().nsMutableDataClass))
        return ObjectKind::Data;
    if (token == reinterpret_cast<uint64_t>(state().nsOperationQueueClass))
        return ObjectKind::OperationQueue;
    if (token == reinterpret_cast<uint64_t>(state().nsErrorClass))
        return ObjectKind::Error;
    if (token == reinterpret_cast<uint64_t>(
                     state().nsPropertyListSerializationClass))
        return ObjectKind::PropertyListSerialization;
    if (token == reinterpret_cast<uint64_t>(state().nsScannerClass))
        return ObjectKind::Scanner;
    if (token == reinterpret_cast<uint64_t>(state().nsExceptionClass))
        return ObjectKind::Exception;
    if (token == reinterpret_cast<uint64_t>(state().nsNotificationClass))
        return ObjectKind::Notification;
    if (token == reinterpret_cast<uint64_t>(
                     state().nsDistributedNotificationCenterClass))
        return ObjectKind::NotificationCenter;
    if (token == reinterpret_cast<uint64_t>(state().nsRunLoopClass))
        return ObjectKind::RunLoop;
    if (token == reinterpret_cast<uint64_t>(state().nsTimerClass))
        return ObjectKind::Timer;
    if (token == reinterpret_cast<uint64_t>(state().nsLocaleClass))
        return ObjectKind::Locale;
    if (token == reinterpret_cast<uint64_t>(state().nsDateFormatterClass))
        return ObjectKind::DateFormatter;
    if (token == reinterpret_cast<uint64_t>(
                     state().nsISO8601DateFormatterClass))
        return ObjectKind::ISO8601DateFormatter;
    if (token == reinterpret_cast<uint64_t>(state().nsFileHandleClass))
        return ObjectKind::FileHandle;
    if (token == reinterpret_cast<uint64_t>(state().nsNullClass))
        return ObjectKind::Null;
    if (token == reinterpret_cast<uint64_t>(state().nsValueTransformerClass))
        return ObjectKind::ValueTransformer;
    if (token == reinterpret_cast<uint64_t>(state().nsDirectoryEnumeratorClass))
        return ObjectKind::DirectoryEnumerator;
    if (token == reinterpret_cast<uint64_t>(state().nsJSONSerializationClass))
        return ObjectKind::JSONSerialization;
    if (token == reinterpret_cast<uint64_t>(state().nsUUIDClass))
        return ObjectKind::UUID;
    if (token == reinterpret_cast<uint64_t>(state().nsSortDescriptorClass))
        return ObjectKind::SortDescriptor;
    if (token == reinterpret_cast<uint64_t>(state().nsPredicateClass))
        return ObjectKind::Predicate;
    if (token == reinterpret_cast<uint64_t>(state().nsMethodSignatureClass))
        return ObjectKind::MethodSignature;
    if (token == reinterpret_cast<uint64_t>(state().nsInvocationClass))
        return ObjectKind::Invocation;
    if (token == reinterpret_cast<uint64_t>(state().nsOperationClass) ||
        token == reinterpret_cast<uint64_t>(state().nsBlockOperationClass))
        return ObjectKind::Operation;
    if (token == reinterpret_cast<uint64_t>(state().nsLockClass) ||
        token == reinterpret_cast<uint64_t>(state().nsRecursiveLockClass))
        return ObjectKind::Lock;
    if (token == reinterpret_cast<uint64_t>(state().nsConditionClass))
        return ObjectKind::Condition;
    if (token == reinterpret_cast<uint64_t>(state().nsFileCoordinatorClass))
        return ObjectKind::FileCoordinator;
    if (token == reinterpret_cast<uint64_t>(state().nsFileWrapperClass))
        return ObjectKind::FileWrapper;
    if (token == reinterpret_cast<uint64_t>(state().nsPointerArrayClass))
        return ObjectKind::PointerArray;
    if (token == reinterpret_cast<uint64_t>(state().nsCoderClass) ||
        token == reinterpret_cast<uint64_t>(state().nsKeyedArchiverClass) ||
        token == reinterpret_cast<uint64_t>(state().nsKeyedUnarchiverClass) ||
        token == reinterpret_cast<uint64_t>(state().nsArchiverClass) ||
        token == reinterpret_cast<uint64_t>(state().nsUnarchiverClass))
        return ObjectKind::Coder;
    if (token == reinterpret_cast<uint64_t>(state().nsDateComponentsClass))
        return ObjectKind::DateComponents;
    if (token == reinterpret_cast<uint64_t>(state().nsCalendarClass))
        return ObjectKind::Calendar;
    if (token == reinterpret_cast<uint64_t>(state().nsTimeZoneClass))
        return ObjectKind::TimeZone;
    if (token == reinterpret_cast<uint64_t>(state().nsURLComponentsClass))
        return ObjectKind::URLComponents;
    if (token == reinterpret_cast<uint64_t>(state().nsURLQueryItemClass))
        return ObjectKind::QueryItem;
    if (token == reinterpret_cast<uint64_t>(state().nsFormatterClass) ||
        token == reinterpret_cast<uint64_t>(state().nsNumberFormatterClass) ||
        token == reinterpret_cast<uint64_t>(state().nsByteCountFormatterClass) ||
        token == reinterpret_cast<uint64_t>(state().nsListFormatterClass))
        return ObjectKind::Formatter;
    if (token == reinterpret_cast<uint64_t>(state().nsProgressClass))
        return ObjectKind::Progress;
    if (token == reinterpret_cast<uint64_t>(state().nsTaskClass))
        return ObjectKind::Task;
    if (token == reinterpret_cast<uint64_t>(state().nsPipeClass))
        return ObjectKind::Pipe;
    if (token == reinterpret_cast<uint64_t>(state().nsStreamClass) ||
        token == reinterpret_cast<uint64_t>(state().nsInputStreamClass) ||
        token == reinterpret_cast<uint64_t>(state().nsOutputStreamClass))
        return ObjectKind::Stream;
    if (token == reinterpret_cast<uint64_t>(state().nsXMLNodeClass) ||
        token == reinterpret_cast<uint64_t>(state().nsXMLElementClass) ||
        token == reinterpret_cast<uint64_t>(state().nsXMLDocumentClass))
        return ObjectKind::XMLNode;
    if (token == reinterpret_cast<uint64_t>(state().nsXMLParserClass))
        return ObjectKind::XMLParser;
    if (token == reinterpret_cast<uint64_t>(state().nsURLRequestClass) ||
        token == reinterpret_cast<uint64_t>(state().nsMutableURLRequestClass))
        return ObjectKind::URLRequest;
    if (token == reinterpret_cast<uint64_t>(state().nsURLSessionClass))
        return ObjectKind::URLSession;
    if (token == reinterpret_cast<uint64_t>(
                     state().nsURLSessionConfigurationClass))
        return ObjectKind::URLSessionConfiguration;
    if (token == reinterpret_cast<uint64_t>(state().nsURLSessionTaskClass))
        return ObjectKind::URLSessionTask;
    if (token == reinterpret_cast<uint64_t>(state().nsHTTPCookieClass))
        return ObjectKind::HTTPCookie;
    if (token == reinterpret_cast<uint64_t>(state().nsUndoManagerClass))
        return ObjectKind::UndoManager;
    if (token == reinterpret_cast<uint64_t>(state().nsObjectClass))
        return ObjectKind::Generic;
    std::string className;
    if (!objc::isWindowsHostClass(reinterpret_cast<void*>(token))) {
        return std::nullopt;
    }
    if (objc::windowsRuntimeClassName(token, className)) {
        if (className.find("String") != std::string::npos) return ObjectKind::String;
        if (className.find("Array") != std::string::npos) return ObjectKind::Array;
        if (className == "NSSet" || className == "NSMutableSet" ||
            className == "NSCountedSet" ||
            className == "NSOrderedSet" || className == "NSMutableOrderedSet" ||
            className == "__NSSetM" || className == "__NSCFSet" ||
            className.find("OrderedSet") != std::string::npos)
            return ObjectKind::Set;
        if (className.find("IndexSet") != std::string::npos)
            return ObjectKind::IndexSet;
        if (className.find("Dictionary") != std::string::npos) return ObjectKind::Dictionary;
        if (className == "NSMapTable") return ObjectKind::MapTable;
        if (className == "NSBundle") return ObjectKind::Bundle;
        if (className == "NSURL") return ObjectKind::URL;
        if (className == "NSPropertyListSerialization")
            return ObjectKind::PropertyListSerialization;
        if (className == "NSScanner") return ObjectKind::Scanner;
        if (className == "NSException") return ObjectKind::Exception;
        if (className == "NSNotification") return ObjectKind::Notification;
        if (className == "NSRunLoop") return ObjectKind::RunLoop;
        if (className == "NSTimer" || className == "NSCFTimer")
            return ObjectKind::Timer;
        if (className == "NSLocale" || className == "__NSCFLocale")
            return ObjectKind::Locale;
        if (className == "NSDateFormatter") return ObjectKind::DateFormatter;
        if (className == "NSISO8601DateFormatter")
            return ObjectKind::ISO8601DateFormatter;
        if (className == "NSFileHandle" ||
            className == "NSConcreteFileHandle")
            return ObjectKind::FileHandle;
        if (className == "NSNull") return ObjectKind::Null;
        if (className == "NSValueTransformer")
            return ObjectKind::ValueTransformer;
        if (className == "NSDirectoryEnumerator")
            return ObjectKind::DirectoryEnumerator;
        if (className == "NSJSONSerialization")
            return ObjectKind::JSONSerialization;
        if (className == "NSUUID") return ObjectKind::UUID;
        if (className == "NSSortDescriptor")
            return ObjectKind::SortDescriptor;
        if (className == "NSPredicate" ||
            className == "NSCompoundPredicate" ||
            className == "NSComparisonPredicate")
            return ObjectKind::Predicate;
        if (className == "NSMethodSignature")
            return ObjectKind::MethodSignature;
        if (className == "NSInvocation") return ObjectKind::Invocation;
        if (className == "NSCountedSet") return ObjectKind::Set;
        if (className == "NSHashTable") return ObjectKind::HashTable;
        if (className == "NSOperation" || className == "NSBlockOperation" ||
            className == "NSInvocationOperation")
            return ObjectKind::Operation;
        if (className == "NSLock" || className == "NSRecursiveLock" ||
            className == "NSDistributedLock")
            return ObjectKind::Lock;
        if (className == "NSCondition") return ObjectKind::Condition;
        if (className == "NSFileCoordinator")
            return ObjectKind::FileCoordinator;
        if (className == "NSFileWrapper") return ObjectKind::FileWrapper;
        if (className == "NSPointerArray")
            return ObjectKind::PointerArray;
        if (className == "NSCoder" || className == "NSKeyedArchiver" ||
            className == "NSKeyedUnarchiver" || className == "NSArchiver" ||
            className == "NSUnarchiver")
            return ObjectKind::Coder;
        if (className == "NSDateComponents")
            return ObjectKind::DateComponents;
        if (className == "NSCalendar" || className == "__NSCalendar")
            return ObjectKind::Calendar;
        if (className == "NSTimeZone" || className == "__NSTimeZone")
            return ObjectKind::TimeZone;
        if (className == "NSURLComponents")
            return ObjectKind::URLComponents;
        if (className == "NSURLQueryItem")
            return ObjectKind::QueryItem;
        if (className == "NSFormatter" || className == "NSNumberFormatter" ||
            className == "NSByteCountFormatter" ||
            className == "NSListFormatter")
            return ObjectKind::Formatter;
        if (className == "NSProgress") return ObjectKind::Progress;
        if (className == "NSTask") return ObjectKind::Task;
        if (className == "NSPipe") return ObjectKind::Pipe;
        if (className == "NSStream" || className == "NSInputStream" ||
            className == "NSOutputStream")
            return ObjectKind::Stream;
        if (className == "NSXMLNode" || className == "NSXMLElement" ||
            className == "NSXMLDocument")
            return ObjectKind::XMLNode;
        if (className == "NSXMLParser") return ObjectKind::XMLParser;
        if (className == "NSURLRequest" || className == "NSMutableURLRequest")
            return ObjectKind::URLRequest;
        if (className == "NSURLSession") return ObjectKind::URLSession;
        if (className == "NSURLSessionConfiguration")
            return ObjectKind::URLSessionConfiguration;
        if (className == "NSURLSessionTask" ||
            className == "NSURLSessionDataTask" ||
            className == "NSURLSessionDownloadTask" ||
            className == "NSURLSessionUploadTask")
            return ObjectKind::URLSessionTask;
        if (className == "NSHTTPCookie") return ObjectKind::HTTPCookie;
        if (className == "NSUndoManager") return ObjectKind::UndoManager;
        if (className == "NSValue" || className == "NSConcreteValue")
            return ObjectKind::Value;
        if (className == "NSNumber" || className == "__NSCFNumber" ||
            className == "NSDecimalNumber") return ObjectKind::Number;
        if (className == "NSRegularExpression")
            return ObjectKind::RegularExpression;
        if (className == "NSTextCheckingResult")
            return ObjectKind::TextCheckingResult;
        if (className == "NSEnumerator")
            return ObjectKind::Enumerator;
        if (className == "NSUserDefaults") return ObjectKind::UserDefaults;
        if (className == "NSProcessInfo") return ObjectKind::ProcessInfo;
        if (className == "NSThread") return ObjectKind::Thread;
        if (className == "NSNotificationCenter" ||
            className == "NSDistributedNotificationCenter")
            return ObjectKind::NotificationCenter;
        if (className == "NSDate") return ObjectKind::Date;
        if (className == "NSFileManager") return ObjectKind::FileManager;
        if (className == "NSOperationQueue") return ObjectKind::OperationQueue;
        if (className == "NSError" || className == "__NSCFError")
            return ObjectKind::Error;
        if (className.find("CharacterSet") != std::string::npos)
            return ObjectKind::CharacterSet;
        if (className.find("Data") != std::string::npos &&
            className.find("Date") == std::string::npos)
            return ObjectKind::Data;
    }
    return std::nullopt;
}bool isGuestAbsolutePath(const char* value) {
    if (value == nullptr || value[0] != '/') return false;
    return std::strchr(value, '\\') == nullptr;
}

std::string guestHome() {
    if (const char* fixed = std::getenv("CFFIXED_USER_HOME");
        isGuestAbsolutePath(fixed)) return fixed;
    if (const char* home = std::getenv("HOME");
        isGuestAbsolutePath(home)) return home;
    return process::ApplicationContainerConfig{}.guestHome;
}

std::string userPath(uint64_t directory, bool expandTilde) {
    const std::string home = expandTilde ? guestHome() : "~";
    switch (directory) {
        case 5: return home + "/Library";
        case 7: return home;
        case 9: return home + "/Documents";
        case 12: return home + "/Desktop";
        case 13: return home + "/Library/Caches";
        case 14: return home + "/Library/Application Support";
        case 15: return home + "/Downloads";
        case 17: return home + "/Movies";
        case 18: return home + "/Music";
        case 19: return home + "/Pictures";
        case 21: return home + "/Public";
        case 22: return home + "/Library/PreferencePanes";
        case 23: return home + "/Library/Application Scripts";
        default: return {};
    }
}void appendDomainPath(std::vector<std::string>& paths,
                      uint64_t directory, uint64_t domain,
                      bool expandTilde) {
    if (domain == 1U) {
        auto path = userPath(directory, expandTilde);
        if (!path.empty()) paths.push_back(std::move(path));
        return;
    }
    if (domain == 2U) {
        if (directory == 1 || directory == 100) paths.emplace_back("/Applications");
        else if (directory == 5 || directory == 101) paths.emplace_back("/Library");
        return;
    }
    if (domain == 4U) {
        if (directory == 1 || directory == 100) paths.emplace_back("/Network/Applications");
        else if (directory == 5 || directory == 101) paths.emplace_back("/Network/Library");
        return;
    }
    if (domain == 8U) {
        if (directory == 1 || directory == 100) paths.emplace_back("/System/Applications");
        else if (directory == 5 || directory == 101) paths.emplace_back("/System/Library");
    }
}uint64_t makeSearchPaths(uint64_t directory, uint64_t domains,
                         bool expandTilde) {
    constexpr std::array<uint64_t, 4> kDomains{1U, 2U, 4U, 8U};
    std::vector<std::string> paths;
    for (const uint64_t domain : kDomains) {
        if ((domains & domain) != 0U)
            appendDomainPath(paths, directory, domain, expandTilde);
    }

    std::vector<uint64_t> strings;
    strings.reserve(paths.size());
    for (auto& path : paths) {
        const uint64_t string = createString(std::move(path));
        if (string == 0) return 0;
        strings.push_back(string);
    }
    return createArray(std::move(strings));
}

uint64_t mainBundleObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().mainBundle != 0) return state().mainBundle;
    }
    std::string path;
    {
        std::lock_guard lock(state().mutex);
        path = state().bundlePath;
    }
    const uint64_t token = createBundleObject(std::move(path));
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().mainBundle == 0) state().mainBundle = token;
    return state().mainBundle;
}

uint64_t standardUserDefaultsObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().standardUserDefaults != 0) return state().standardUserDefaults;
    }
    void* object = objc::createWindowsHostObject(state().nsUserDefaultsClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    if (state().standardUserDefaults == 0) {
        state().standardUserDefaults = token;
        state().objects.emplace(token, ObjectPayload{ObjectKind::UserDefaults});
        return token;
    }
    return state().standardUserDefaults;
}

uint64_t fileManagerObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().fileManagerObject != 0) return state().fileManagerObject;
    }
    void* object = objc::createWindowsHostObject(state().nsFileManagerClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    if (state().fileManagerObject == 0) {
        state().fileManagerObject = token;
        state().objects.emplace(token, ObjectPayload{ObjectKind::FileManager});
        return token;
    }
    return state().fileManagerObject;
}

uint64_t notificationCenterObjectForClass(uint64_t classToken) {
    if (!ensureClasses()) return 0;
    if (classToken == 0) {
        classToken = reinterpret_cast<uint64_t>(state().nsNotificationCenterClass);
    }
    const bool distributed =
        classToken != reinterpret_cast<uint64_t>(state().nsNotificationCenterClass);
    {
        std::lock_guard lock(state().mutex);
        const uint64_t existing = distributed
            ? state().distributedNotificationCenterObject
            : state().notificationCenterObject;
        if (existing != 0) return existing;
    }
    void* object = objc::createWindowsHostObject(
        reinterpret_cast<void*>(classToken));
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    uint64_t& slot = distributed
        ? state().distributedNotificationCenterObject
        : state().notificationCenterObject;
    if (slot == 0) {
        slot = token;
        state().objects.emplace(token,
                                ObjectPayload{ObjectKind::NotificationCenter});
        return token;
    }
    return slot;
}

uint64_t notificationCenterObject() {
    return notificationCenterObjectForClass(0);
}

uint64_t processInfoObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().processInfo != 0) return state().processInfo;
    }
    void* object = objc::createWindowsHostObject(state().nsProcessInfoClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    if (state().processInfo == 0) {
        state().processInfo = token;
        state().objects.emplace(token, ObjectPayload{ObjectKind::ProcessInfo});
        return token;
    }
    return state().processInfo;
}

uint64_t processNameObject() {
    std::string name;
    {
        std::lock_guard lock(state().mutex);
        if (state().processNameObject != 0) return state().processNameObject;
        name = state().processName;
    }
    const uint64_t token = createString(std::move(name));
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().processNameObject == 0) state().processNameObject = token;
    return state().processNameObject;
}

uint64_t currentThreadObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().currentThread != 0) return state().currentThread;
    }
    void* object = objc::createWindowsHostObject(state().nsThreadClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    if (state().currentThread == 0) {
        state().currentThread = token;
        state().objects.emplace(token, ObjectPayload{ObjectKind::Thread});
        return token;
    }
    return state().currentThread;
}

uint64_t threadDictionaryObject() {
    if (!ensureClasses()) return 0;
    {
        std::lock_guard lock(state().mutex);
        if (state().threadDictionary != 0) return state().threadDictionary;
    }
    const uint64_t token = createDictionary({});
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().threadDictionary == 0) state().threadDictionary = token;
    return state().threadDictionary;
}

std::array<int64_t, 3> guestOperatingSystemVersion() {
    constexpr std::array<int64_t, 3> kDefault{26, 0, 0};
    const char* configured = std::getenv("MOSAIC_DARWIN_OS_VERSION");
    if (configured == nullptr || configured[0] == '\0') return kDefault;

    std::array<int64_t, 3> result{};
    std::string_view remaining(configured);
    size_t index = 0;
    while (!remaining.empty() && index < result.size()) {
        const size_t separator = remaining.find('.');
        const std::string_view component = remaining.substr(0, separator);
        uint64_t parsed = 0;
        const auto conversion = std::from_chars(
            component.data(), component.data() + component.size(), parsed);
        if (component.empty() || conversion.ec != std::errc{} ||
            conversion.ptr != component.data() + component.size() ||
            parsed > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
            return kDefault;
        }
        result[index++] = static_cast<int64_t>(parsed);
        if (separator == std::string_view::npos) {
            remaining = {};
            break;
        }
        remaining.remove_prefix(separator + 1);
    }
    if (!remaining.empty()) return kDefault;
    return result;
}

uint64_t processEnvironmentObject() {
    {
        std::lock_guard lock(state().mutex);
        if (state().processEnvironment != 0) return state().processEnvironment;
    }
    std::unordered_map<std::string, uint64_t> values;
    for (const char* entry : platform::environmentPointers()) {
        if (entry == nullptr) continue;
        const std::string_view text(entry);
        const size_t separator = text.find('=');
        if (separator == std::string_view::npos || separator == 0) continue;
        const uint64_t value = createString(std::string(text.substr(separator + 1)));
        if (value == 0) return 0;
        values.insert_or_assign(std::string(text.substr(0, separator)), value);
    }
    const uint64_t token = createDictionary(std::move(values));
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    if (state().processEnvironment == 0) state().processEnvironment = token;
    return state().processEnvironment;
}

bool defaultsKey(const exec::AArch64GuestServiceCallFrame& frame,
                 uint64_t token, std::string& key) {
    return token != 0 && win32FoundationStringValue(frame, token, key);
}

uint64_t createHostObjectWithPayload(void* hostClass, ObjectPayload payload) {
    if (!ensureClasses() || hostClass == nullptr) return 0;
    void* object = objc::createWindowsHostObject(hostClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

std::array<uint8_t, 16> generateUUIDBytes() {
    std::array<uint8_t, 16> bytes{};
    const uint64_t seed =
        static_cast<uint64_t>(std::chrono::high_resolution_clock::now()
                                  .time_since_epoch().count()) ^
        reinterpret_cast<uintptr_t>(&bytes);
    std::mt19937_64 generator(seed ^ (seed >> 29));
    for (size_t index = 0; index < 16; index += 8) {
        const uint64_t value = generator();
        std::memcpy(bytes.data() + index, &value, sizeof(value));
    }
    bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0fU) | 0x40U);
    bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3fU) | 0x80U);
    return bytes;
}

int hexDigitValue(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

bool parseUUIDString(std::string_view text,
                     std::array<uint8_t, 16>& bytes) {
    std::string compact;
    compact.reserve(32);
    for (const char ch : text) {
        if (ch == '-') continue;
        if (hexDigitValue(ch) < 0) return false;
        compact.push_back(ch);
    }
    if (compact.size() != 32) return false;
    for (size_t index = 0; index < 16; ++index) {
        const int high = hexDigitValue(compact[index * 2]);
        const int low = hexDigitValue(compact[index * 2 + 1]);
        if (high < 0 || low < 0) return false;
        bytes[index] = static_cast<uint8_t>((high << 4) | low);
    }
    return true;
}

std::string formatUUIDBytes(const std::array<uint8_t, 16>& bytes) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string result;
    result.reserve(36);
    for (size_t index = 0; index < 16; ++index) {
        if (index == 4 || index == 6 || index == 8 || index == 10) {
            result.push_back('-');
        }
        result.push_back(kHex[bytes[index] >> 4]);
        result.push_back(kHex[bytes[index] & 0x0fU]);
    }
    return result;
}

uint64_t createUUIDObjectFromBytes(const std::array<uint8_t, 16>& bytes) {
    ObjectPayload payload;
    payload.kind = ObjectKind::UUID;
    payload.valueBytes.assign(reinterpret_cast<const char*>(bytes.data()),
                              bytes.size());
    payload.text = formatUUIDBytes(bytes);
    payload.valid = true;
    return createHostObjectWithPayload(state().nsUUIDClass,
                                       std::move(payload));
}

uint64_t createUUIDObject() {
    if (!ensureClasses()) return 0;
    return createUUIDObjectFromBytes(generateUUIDBytes());
}

uint64_t createSortDescriptorObject(std::string key, bool ascending,
                                    uint64_t selectorToken) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::SortDescriptor;
    payload.text = std::move(key);
    payload.ascending = ascending;
    payload.selectorToken = selectorToken;
    return createHostObjectWithPayload(state().nsSortDescriptorClass,
                                       std::move(payload));
}

std::string formatFoundationValue(double value);
uint64_t createPredicateBlockObject(uint64_t block);
uint64_t createCompoundPredicateObject(std::string format,
                                       std::vector<uint64_t> subpredicates);

uint64_t createPredicateObject(std::string format,
                               std::vector<uint64_t> arguments) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Predicate;
    payload.text = std::move(format);
    payload.values = std::move(arguments);
    payload.valid = true;
    return createHostObjectWithPayload(state().nsPredicateClass,
                                       std::move(payload));
}

size_t predicateFormatConversionCount(std::string_view format) {
    size_t count = 0;
    size_t index = 0;
    while (index < format.size()) {
        if (format[index++] != '%') continue;
        if (index >= format.size()) break;
        if (format[index] == '%') {
            ++index;
            continue;
        }
        while (index < format.size() &&
               std::strchr("-+ #0'", format[index]) != nullptr) {
            ++index;
        }
        while (index < format.size() && format[index] >= '0' &&
               format[index] <= '9') {
            ++index;
        }
        if (index < format.size() && format[index] == '.') {
            ++index;
            while (index < format.size() && format[index] >= '0' &&
                   format[index] <= '9') {
                ++index;
            }
        }
        while (index < format.size() &&
               (format[index] == 'h' || format[index] == 'l' ||
                format[index] == 'j' || format[index] == 'z' ||
                format[index] == 't' || format[index] == 'L')) {
            ++index;
        }
        if (index >= format.size()) break;
        ++index;
        ++count;
    }
    return count;
}

std::vector<uint64_t> collectPredicateStackArguments(
    const exec::AArch64GuestServiceCallFrame& frame,
    std::string_view format) {
    const size_t count = predicateFormatConversionCount(format);
    std::vector<uint64_t> arguments;
    arguments.reserve(count);
    for (size_t slot = 0; slot < count; ++slot) {
        uint64_t value = 0;
        if (!readFoundationStackSlot(frame, slot, value)) value = 0;
        arguments.push_back(value);
    }
    return arguments;
}

uint64_t copyArrayPayloadValues(uint64_t token,
                                std::vector<uint64_t>& values) {
    values.clear();
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(token);
    if (found == state().objects.end()) return 0;
    if (found->second.kind == ObjectKind::Array) {
        values = found->second.values;
        return static_cast<uint64_t>(found->second.kind);
    }
    return 0;
}

void skipObjCEncodingType(std::string_view types, size_t& index,
                          int depth) {
    if (depth > 64) {
        index = types.size();
        return;
    }
    while (index < types.size() &&
           std::strchr("rnNoORVA", types[index]) != nullptr) {
        ++index;
    }
    while (index < types.size() && types[index] >= '0' &&
           types[index] <= '9') {
        ++index;
    }
    if (index >= types.size()) return;
    const char code = types[index++];
    if (code == '@') {
        if (index < types.size() && types[index] == '"') {
            ++index;
            while (index < types.size() && types[index] != '"') ++index;
            if (index < types.size()) ++index;
        }
    } else if (code == '^') {
        skipObjCEncodingType(types, index, depth + 1);
    } else if (code == 'b') {
        while (index < types.size() && types[index] >= '0' &&
               types[index] <= '9') {
            ++index;
        }
    } else if (code == '[') {
        while (index < types.size() && types[index] >= '0' &&
               types[index] <= '9') {
            ++index;
        }
        skipObjCEncodingType(types, index, depth + 1);
        if (index < types.size() && types[index] == ']') ++index;
    } else if (code == '{' || code == '(') {
        const char closing = code == '{' ? '}' : ')';
        while (index < types.size() && types[index] != '=' &&
               types[index] != closing) {
            ++index;
        }
        if (index < types.size() && types[index] == '=') {
            ++index;
            while (index < types.size() && types[index] != closing) {
                const size_t before = index;
                skipObjCEncodingType(types, index, depth + 1);
                if (index == before) ++index;
            }
        }
        if (index < types.size() && types[index] == closing) ++index;
    } else if (code == '"') {
        while (index < types.size() && types[index] != '"') ++index;
        if (index < types.size()) ++index;
    }
}

std::vector<std::string> parseObjCTypeEncodings(std::string_view types) {
    std::vector<std::string> encodings;
    size_t index = 0;
    while (index < types.size() && types[index] != '\0') {
        const size_t start = index;
        skipObjCEncodingType(types, index, 0);
        if (index <= start) {
            index = start + 1;
            continue;
        }
        encodings.emplace_back(types.substr(start, index - start));
        if (encodings.size() > 4096) break;
    }
    return encodings;
}

uint64_t createMethodSignatureObject(std::string types) {
    if (!ensureClasses()) return 0;
    const auto encodings = parseObjCTypeEncodings(types);
    if (encodings.empty()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::MethodSignature;
    payload.text = std::move(types);
    payload.valueType = encodings.front();
    payload.integerValue = static_cast<int64_t>(encodings.size());
    size_t returnLength = foundationValueTypeSize(payload.valueType);
    if (payload.valueType == "v") returnLength = 0;
    else if (returnLength == 0) returnLength = 8;
    payload.scalarValue = static_cast<double>(returnLength);
    payload.valid = true;
    return createHostObjectWithPayload(state().nsMethodSignatureClass,
                                       std::move(payload));
}

uint64_t createInvocationObject(uint64_t signatureToken) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Invocation;
    payload.invocationSignature = signatureToken;
    payload.valid = true;
    return createHostObjectWithPayload(state().nsInvocationClass,
                                       std::move(payload));
}

uint64_t createOperationObject(bool blockOperation, uint64_t block = 0) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Operation;
    payload.blockToken = block;
    payload.blockOperation = blockOperation;
    payload.ready = true;
    payload.valid = true;
    return createHostObjectWithPayload(
        blockOperation ? state().nsBlockOperationClass
                       : state().nsOperationClass,
        std::move(payload));
}

uint64_t createHashTableObject() {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::HashTable;
    return createHostObjectWithPayload(state().nsHashTableClass,
                                       std::move(payload));
}

uint64_t createLockObject(bool recursive) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Lock;
    payload.valid = recursive;
    return createHostObjectWithPayload(
        recursive ? state().nsRecursiveLockClass : state().nsLockClass,
        std::move(payload));
}

uint64_t createConditionObject() {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Condition;
    return createHostObjectWithPayload(state().nsConditionClass,
                                       std::move(payload));
}

uint64_t createFileCoordinatorObject() {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::FileCoordinator;
    return createHostObjectWithPayload(state().nsFileCoordinatorClass,
                                       std::move(payload));
}

uint64_t createFileWrapperObject() {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::FileWrapper;
    return createHostObjectWithPayload(state().nsFileWrapperClass,
                                       std::move(payload));
}

uint64_t createPointerArrayObject(std::vector<uint64_t> values = {},
                                  bool strong = false) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::PointerArray;
    payload.values = std::move(values);
    payload.valid = strong;
    return createHostObjectWithPayload(state().nsPointerArrayClass,
                                       std::move(payload));
}

uint64_t createDateComponentsObject() {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::DateComponents;
    return createHostObjectWithPayload(state().nsDateComponentsClass,
                                       std::move(payload));
}

uint64_t createCalendarObject(std::string identifier = "gregorian") {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Calendar;
    payload.text = std::move(identifier);
    payload.objectCounts[1] = 1;  // firstWeekday (Sunday)
    payload.objectCounts[2] = 1;  // minimumDaysInFirstWeek
    return createHostObjectWithPayload(state().nsCalendarClass,
                                       std::move(payload));
}

uint64_t createTimeZoneObject(std::string name = "GMT",
                              int64_t secondsFromGMT = 0) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::TimeZone;
    payload.text = std::move(name);
    payload.integerValue = secondsFromGMT;
    return createHostObjectWithPayload(state().nsTimeZoneClass,
                                       std::move(payload));
}

uint64_t createURLComponentsObject(std::string text = {}) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::URLComponents;
    payload.text = std::move(text);
    return createHostObjectWithPayload(state().nsURLComponentsClass,
                                       std::move(payload));
}

uint64_t createQueryItemObject(std::string name, uint64_t valueToken) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::QueryItem;
    payload.text = std::move(name);
    payload.pointerValue = valueToken;
    return createHostObjectWithPayload(state().nsURLQueryItemClass,
                                       std::move(payload));
}

uint64_t createFormatterObject(void* hostClass, std::string format = {}) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Formatter;
    payload.text = std::move(format);
    payload.objectCounts[1] = 0;    // numberStyle
    payload.objectCounts[2] = 1;    // minimumIntegerDigits
    payload.objectCounts[3] = 3;    // maximumFractionDigits
    payload.objectCounts[4] = 0;    // minimumFractionDigits
    payload.objectCounts[5] = 0;    // usesGroupingSeparator
    payload.valid = true;
    return createHostObjectWithPayload(hostClass, std::move(payload));
}

uint64_t createProgressObject(int64_t totalUnitCount = 0) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Progress;
    payload.integerValue = totalUnitCount;
    payload.scalarValue = 0.0;
    return createHostObjectWithPayload(state().nsProgressClass,
                                       std::move(payload));
}

uint64_t createTaskObject(std::string launchPath = {},
                          std::vector<uint64_t> arguments = {}) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Task;
    payload.text = std::move(launchPath);
    payload.values = std::move(arguments);
    return createHostObjectWithPayload(state().nsTaskClass,
                                       std::move(payload));
}

uint64_t createPipeObject() {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Pipe;
    return createHostObjectWithPayload(state().nsPipeClass,
                                       std::move(payload));
}

uint64_t createStreamObject(void* hostClass, bool input,
                            std::string data = {}) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Stream;
    payload.valid = input;
    payload.text = std::move(data);
    payload.utf8Address = allocateFoundationCString(payload.text);
    return createHostObjectWithPayload(hostClass, std::move(payload));
}

uint64_t createXMLNodeObject(void* hostClass, std::string xml = {}) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::XMLNode;
    payload.text = std::move(xml);
    return createHostObjectWithPayload(hostClass, std::move(payload));
}

uint64_t createURLRequestObject(void* hostClass, uint64_t urlToken = 0) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::URLRequest;
    payload.targetToken = urlToken;
    payload.text = "GET";
    payload.valid = hostClass == state().nsMutableURLRequestClass;
    return createHostObjectWithPayload(hostClass, std::move(payload));
}

uint64_t createSimpleTokenObject(void* hostClass) {
    if (!ensureClasses() || hostClass == nullptr) return 0;
    void* object = objc::createWindowsHostObject(hostClass);
    if (object == nullptr) return 0;
    return reinterpret_cast<uint64_t>(object);
}

uint64_t createKindTokenObject(void* hostClass, ObjectKind kind) {
    if (!ensureClasses() || hostClass == nullptr) return 0;
    void* object = objc::createWindowsHostObject(hostClass);
    if (object == nullptr) return 0;
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    ObjectPayload payload;
    payload.kind = kind;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, std::move(payload));
    return token;
}

std::string newFoundationArchiveId() {
    std::lock_guard lock(state().mutex);
    return "A" + std::to_string(state().nextArchiveId++);
}

uint64_t createCoderObject(void* hostClass, bool reading,
                           std::string archiveId = {}) {
    if (!ensureClasses()) return 0;
    if (archiveId.empty()) archiveId = newFoundationArchiveId();
    ObjectPayload payload;
    payload.kind = ObjectKind::Coder;
    payload.text = archiveId;
    payload.valid = reading;
    const uint64_t token = createHostObjectWithPayload(hostClass,
                                                       std::move(payload));
    if (token != 0) {
        std::lock_guard lock(state().mutex);
        state().archiveFields.try_emplace(archiveId);
    }
    return token;
}

std::string foundationArchiveIdFromPayload(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t dataToken) {
    if (dataToken == 0) return {};
    std::string text;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(dataToken);
        if (found != state().objects.end() &&
            (found->second.kind == ObjectKind::Data ||
             found->second.kind == ObjectKind::String)) {
            text = found->second.text;
        }
    }
    if (text.empty()) {
        (void)win32FoundationStringValue(frame, dataToken, text);
    }
    constexpr std::string_view prefix = "MOSAICARCH:";
    if (text.size() > prefix.size() &&
        text.compare(0, prefix.size(), prefix) == 0) {
        return text.substr(prefix.size());
    }
    return {};
}

uint64_t createJSONSerializationObject() {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::JSONSerialization;
    return createHostObjectWithPayload(state().nsJSONSerializationClass,
                                       std::move(payload));
}

class JsonParser {
public:
    explicit JsonParser(std::string_view input) : input_(input) {}

    bool parse(uint64_t& out) {
        if (input_.size() >= 3 &&
            static_cast<unsigned char>(input_[0]) == 0xef &&
            static_cast<unsigned char>(input_[1]) == 0xbb &&
            static_cast<unsigned char>(input_[2]) == 0xbf) {
            position_ = 3;
        }
        if (!parseValue(out)) return false;
        skipWhitespace();
        return position_ == input_.size();
    }

private:
    void skipWhitespace() {
        while (position_ < input_.size()) {
            const char ch = input_[position_];
            if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
                ++position_;
            } else {
                break;
            }
        }
    }

    bool consumeLiteral(std::string_view literal) {
        if (input_.substr(position_, literal.size()) != literal) return false;
        position_ += literal.size();
        return true;
    }

    bool parseValue(uint64_t& out) {
        out = 0;
        if (++depth_ > 256) return false;
        skipWhitespace();
        if (position_ >= input_.size()) {
            --depth_;
            return false;
        }
        const char ch = input_[position_];
        bool ok = false;
        if (ch == '{') {
            ok = parseObject(out);
        } else if (ch == '[') {
            ok = parseArray(out);
        } else if (ch == '"') {
            std::string text;
            if (parseString(text)) {
                out = createString(std::move(text));
                ok = out != 0;
            }
        } else if (ch == 't') {
            if (consumeLiteral("true")) {
                out = createNumberObject("1");
                ok = out != 0;
            }
        } else if (ch == 'f') {
            if (consumeLiteral("false")) {
                out = createNumberObject("0");
                ok = out != 0;
            }
        } else if (ch == 'n') {
            if (consumeLiteral("null")) {
                out = nullObject();
                ok = out != 0;
            }
        } else if (ch == '-' || (ch >= '0' && ch <= '9')) {
            ok = parseNumber(out);
        }
        --depth_;
        return ok;
    }

    bool parseNumber(uint64_t& out) {
        const size_t start = position_;
        if (position_ < input_.size() && input_[position_] == '-') {
            ++position_;
        }
        if (position_ >= input_.size()) return false;
        if (input_[position_] == '0') {
            ++position_;
        } else if (input_[position_] >= '1' && input_[position_] <= '9') {
            while (position_ < input_.size() &&
                   input_[position_] >= '0' && input_[position_] <= '9') {
                ++position_;
            }
        } else {
            return false;
        }
        if (position_ < input_.size() && input_[position_] == '.') {
            ++position_;
            const size_t digitsStart = position_;
            while (position_ < input_.size() &&
                   input_[position_] >= '0' && input_[position_] <= '9') {
                ++position_;
            }
            if (position_ == digitsStart) return false;
        }
        if (position_ < input_.size() &&
            (input_[position_] == 'e' || input_[position_] == 'E')) {
            ++position_;
            if (position_ < input_.size() &&
                (input_[position_] == '+' || input_[position_] == '-')) {
                ++position_;
            }
            const size_t digitsStart = position_;
            while (position_ < input_.size() &&
                   input_[position_] >= '0' && input_[position_] <= '9') {
                ++position_;
            }
            if (position_ == digitsStart) return false;
        }
        const std::string raw(input_.substr(start, position_ - start));
        char* end = nullptr;
        const double value = std::strtod(raw.c_str(), &end);
        if (end == nullptr || *end != '\0' || !std::isfinite(value)) {
            return false;
        }
        out = createNumberObject(raw);
        return out != 0;
    }

    bool parseString(std::string& out) {
        out.clear();
        if (position_ >= input_.size() || input_[position_] != '"') {
            return false;
        }
        ++position_;
        while (position_ < input_.size()) {
            const unsigned char ch =
                static_cast<unsigned char>(input_[position_++]);
            if (ch == '"') return true;
            if (ch < 0x20) return false;
            if (ch != '\\') {
                out.push_back(static_cast<char>(ch));
                continue;
            }
            if (position_ >= input_.size()) return false;
            const char escaped = input_[position_++];
            switch (escaped) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t codePoint = 0;
                    if (!parseHex4(codePoint)) return false;
                    if (codePoint >= 0xd800 && codePoint <= 0xdbff) {
                        if (position_ + 1 < input_.size() &&
                            input_[position_] == '\\' &&
                            input_[position_ + 1] == 'u') {
                            position_ += 2;
                            uint32_t low = 0;
                            if (!parseHex4(low)) return false;
                            if (low >= 0xdc00 && low <= 0xdfff) {
                                codePoint = 0x10000 +
                                    ((codePoint - 0xd800) << 10) +
                                    (low - 0xdc00);
                            } else {
                                codePoint = 0xfffd;
                            }
                        } else {
                            codePoint = 0xfffd;
                        }
                    } else if (codePoint >= 0xdc00 && codePoint <= 0xdfff) {
                        codePoint = 0xfffd;
                    }
                    appendUtf8CodePoint(out, codePoint);
                    break;
                }
                default:
                    return false;
            }
        }
        return false;
    }

    bool parseHex4(uint32_t& value) {
        if (position_ + 4 > input_.size()) return false;
        value = 0;
        for (size_t index = 0; index < 4; ++index) {
            const int digit = hexDigitValue(input_[position_++]);
            if (digit < 0) return false;
            value = (value << 4) | static_cast<uint32_t>(digit);
        }
        return true;
    }

    bool parseArray(uint64_t& out) {
        ++position_;
        std::vector<uint64_t> values;
        skipWhitespace();
        if (position_ < input_.size() && input_[position_] == ']') {
            ++position_;
            out = createArray({});
            return out != 0;
        }
        while (position_ < input_.size()) {
            uint64_t value = 0;
            if (!parseValue(value)) return false;
            values.push_back(value);
            skipWhitespace();
            if (position_ >= input_.size()) return false;
            if (input_[position_] == ',') {
                ++position_;
                continue;
            }
            if (input_[position_] == ']') {
                ++position_;
                out = createArray(std::move(values));
                return out != 0;
            }
            return false;
        }
        return false;
    }

    bool parseObject(uint64_t& out) {
        ++position_;
        std::unordered_map<std::string, uint64_t> values;
        skipWhitespace();
        if (position_ < input_.size() && input_[position_] == '}') {
            ++position_;
            out = createDictionary({});
            return out != 0;
        }
        while (position_ < input_.size()) {
            skipWhitespace();
            std::string key;
            if (!parseString(key)) return false;
            skipWhitespace();
            if (position_ >= input_.size() || input_[position_] != ':') {
                return false;
            }
            ++position_;
            uint64_t value = 0;
            if (!parseValue(value)) return false;
            values.insert_or_assign(std::move(key), value);
            skipWhitespace();
            if (position_ >= input_.size()) return false;
            if (input_[position_] == ',') {
                ++position_;
                continue;
            }
            if (input_[position_] == '}') {
                ++position_;
                out = createDictionary(std::move(values));
                return out != 0;
            }
            return false;
        }
        return false;
    }

    std::string_view input_;
    size_t position_ = 0;
    int depth_ = 0;
};

bool jsonValueIsValid(uint64_t token, int depth) {
    if (token == 0 || depth > 256) return false;
    ObjectPayload payload;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(token);
        if (found == state().objects.end()) return false;
        payload = found->second;
    }
    if (payload.kind == ObjectKind::String ||
        payload.kind == ObjectKind::Null) {
        return true;
    }
    if (payload.kind == ObjectKind::Number) {
        char* end = nullptr;
        const double value = std::strtod(payload.text.c_str(), &end);
        return payload.text != "true" && payload.text != "false" &&
            end != nullptr && *end == '\0' && std::isfinite(value);
    }
    if (payload.kind == ObjectKind::Array) {
        for (const uint64_t value : payload.values) {
            if (!jsonValueIsValid(value, depth + 1)) return false;
        }
        return true;
    }
    if (payload.kind == ObjectKind::Dictionary) {
        for (const auto& [key, value] : payload.keyedValues) {
            (void)key;
            if (!jsonValueIsValid(value, depth + 1)) return false;
        }
        return true;
    }
    return false;
}

void appendJsonString(std::string& out, std::string_view text) {
    out.push_back('"');
    for (const unsigned char ch : text) {
        switch (ch) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20) {
                    char buffer[8]{};
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                                  static_cast<unsigned int>(ch));
                    out += buffer;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
}

bool serializeJsonValue(uint64_t token, std::string& out, int depth) {
    if (token == 0 || depth > 256) return false;
    ObjectPayload payload;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(token);
        if (found == state().objects.end()) return false;
        payload = found->second;
    }
    switch (payload.kind) {
        case ObjectKind::String:
            appendJsonString(out, payload.text);
            return true;
        case ObjectKind::Null:
            out += "null";
            return true;
        case ObjectKind::Number: {
            if (payload.text == "true" || payload.text == "YES") {
                out += "true";
                return true;
            }
            if (payload.text == "false" || payload.text == "NO") {
                out += "false";
                return true;
            }
            char* end = nullptr;
            const double value = std::strtod(payload.text.c_str(), &end);
            if (end == nullptr || *end != '\0' || !std::isfinite(value)) {
                return false;
            }
            out += payload.text;
            return true;
        }
        case ObjectKind::Array: {
            out.push_back('[');
            for (size_t index = 0; index < payload.values.size(); ++index) {
                if (index != 0) out.push_back(',');
                if (!serializeJsonValue(payload.values[index], out,
                                        depth + 1)) {
                    return false;
                }
            }
            out.push_back(']');
            return true;
        }
        case ObjectKind::Dictionary: {
            std::vector<std::pair<std::string, uint64_t>> entries;
            entries.reserve(payload.keyedValues.size());
            for (const auto& entry : payload.keyedValues) {
                entries.push_back(entry);
            }
            std::sort(entries.begin(), entries.end(),
                      [](const auto& left, const auto& right) {
                          return left.first < right.first;
                      });
            out.push_back('{');
            for (size_t index = 0; index < entries.size(); ++index) {
                if (index != 0) out.push_back(',');
                appendJsonString(out, entries[index].first);
                out.push_back(':');
                if (!serializeJsonValue(entries[index].second, out,
                                        depth + 1)) {
                    return false;
                }
            }
            out.push_back('}');
            return true;
        }
        default:
            return false;
    }
}

core::Status dispatchClassMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    ObjectKind kind, uint64_t classToken, std::string_view selector,
    bool& handled) {
    handled = true;
    if (kind == ObjectKind::Coder) {
        auto storeRoot = [&](uint64_t root) {
            const std::string id = newFoundationArchiveId();
            {
                std::lock_guard lock(state().mutex);
                state().archiveRoots[id] = root;
            }
            return createDataObject("MOSAICARCH:" + id);
        };
        auto lookupArchive = [&](const std::string& id) -> uint64_t {
            if (id.empty()) return 0;
            std::lock_guard lock(state().mutex);
            const auto found = state().archiveRoots.find(id);
            return found == state().archiveRoots.end() ? 0 : found->second;
        };
        if (selector == "archivedDataWithRootObject:") {
            frame.generalPurpose[0] = storeRoot(frame.generalPurpose[2]);
            return core::Status::ok();
        }
        if (selector == "archivedDataWithRootObject:requiringSecureCoding:error:" ||
            selector == "archivedDataWithRootObject:requiringSecureCoding:error:") {
            const uint64_t data = storeRoot(frame.generalPurpose[2]);
            if (data == 0) {
                writeFoundationGuestErrorToken(frame, frame.generalPurpose[4], 3840);
                frame.generalPurpose[0] = 0;
            } else {
                clearFoundationGuestErrorPointer(frame, frame.generalPurpose[4]);
                frame.generalPurpose[0] = data;
            }
            return core::Status::ok();
        }
        if (selector == "archiveRootObject:toFile:" ||
            selector == "archiveRootObject:toFile:atomically:") {
            const std::string path =
                foundationPathArgument(frame, frame.generalPurpose[3]);
            const std::string id = newFoundationArchiveId();
            {
                std::lock_guard lock(state().mutex);
                state().archiveRoots[id] = frame.generalPurpose[2];
            }
            const std::string bytes = "MOSAICARCH:" + id;
            std::ofstream stream(hostPathForFoundationPath(path),
                                 std::ios::binary | std::ios::trunc);
            const bool ok = stream &&
                static_cast<bool>(stream.write(
                    bytes.data(), static_cast<std::streamsize>(bytes.size())));
            frame.generalPurpose[0] = ok ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "unarchiveObjectWithData:" ||
            selector == "unarchiveTopLevelObjectWithData:" ||
            selector == "unarchiveTopLevelObjectWithData:error:") {
            const std::string id = foundationArchiveIdFromPayload(
                frame, frame.generalPurpose[2]);
            const uint64_t root = lookupArchive(id);
            if (selector == "unarchiveTopLevelObjectWithData:error:") {
                if (root == 0) {
                    writeFoundationGuestErrorToken(
                        frame, frame.generalPurpose[3], 4865);
                } else {
                    clearFoundationGuestErrorPointer(
                        frame, frame.generalPurpose[3]);
                }
            }
            frame.generalPurpose[0] = root;
            return core::Status::ok();
        }
        if (selector == "unarchiveObjectWithFile:") {
            const std::string path =
                foundationPathArgument(frame, frame.generalPurpose[2]);
            std::string bytes;
            uint64_t root = 0;
            if (readFoundationFileData(path, bytes) ==
                FoundationFileReadResult::Ok) {
                constexpr std::string_view prefix = "MOSAICARCH:";
                if (bytes.size() > prefix.size() &&
                    bytes.compare(0, prefix.size(), prefix) == 0) {
                    root = lookupArchive(bytes.substr(prefix.size()));
                }
            }
            frame.generalPurpose[0] = root;
            return core::Status::ok();
        }
        if (selector == "unarchivedObjectOfClass:fromData:error:" ||
            selector == "unarchivedObjectOfClasses:fromData:error:") {
            const std::string id = foundationArchiveIdFromPayload(
                frame, frame.generalPurpose[3]);
            const uint64_t root = lookupArchive(id);
            if (root == 0) {
                writeFoundationGuestErrorToken(
                    frame, frame.generalPurpose[4], 4865);
            } else {
                clearFoundationGuestErrorPointer(frame, frame.generalPurpose[4]);
            }
            frame.generalPurpose[0] = root;
            return core::Status::ok();
        }
        if (selector == "supportsSecureCoding" ||
            selector == "requiresSecureCoding") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Calendar) {
        if (selector == "currentCalendar" ||
            selector == "autoupdatingCurrentCalendar") {
            frame.generalPurpose[0] = createCalendarObject("gregorian");
            return core::Status::ok();
        }
        if (selector == "calendarWithIdentifier:") {
            std::string identifier;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2],
                                             identifier);
            if (identifier.empty()) identifier = "gregorian";
            frame.generalPurpose[0] =
                createCalendarObject(std::move(identifier));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::TimeZone) {
        if (selector == "systemTimeZone" || selector == "localTimeZone") {
            frame.generalPurpose[0] = createTimeZoneObject("GMT", 0);
            return core::Status::ok();
        }
        if (selector == "defaultTimeZone") {
            uint64_t cached = 0;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().defaultObjects.find("timezone");
                if (found != state().defaultObjects.end()) cached = found->second;
            }
            if (cached == 0) {
                cached = createTimeZoneObject("GMT", 0);
                std::lock_guard lock(state().mutex);
                state().defaultObjects["timezone"] = cached;
            }
            frame.generalPurpose[0] = cached;
            return core::Status::ok();
        }
        if (selector == "setDefaultTimeZone:") {
            std::lock_guard lock(state().mutex);
            state().defaultObjects["timezone"] = frame.generalPurpose[2];
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "timeZoneWithName:" ||
            selector == "timeZoneWithAbbreviation:" ||
            selector == "timeZoneWithName:data:") {
            std::string name;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2],
                                             name);
            frame.generalPurpose[0] =
                createTimeZoneObject(name.empty() ? "GMT" : name, 0);
            return core::Status::ok();
        }
        if (selector == "timeZoneForSecondsFromGMT:") {
            const int64_t offset = static_cast<int64_t>(frame.generalPurpose[2]);
            const std::string name = offset == 0
                ? "GMT" : "GMT" + std::to_string(offset / 3600);
            frame.generalPurpose[0] = createTimeZoneObject(name, offset);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::URLComponents) {
        if (selector == "componentsWithString:") {
            std::string text;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2],
                                             text);
            frame.generalPurpose[0] =
                createURLComponentsObject(std::move(text));
            return core::Status::ok();
        }
        if (selector == "componentsWithURL:resolvingAgainstBaseURL:") {
            std::string text = foundationPathArgument(
                frame, frame.generalPurpose[2]);
            frame.generalPurpose[0] =
                createURLComponentsObject(std::move(text));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::QueryItem &&
        selector == "queryItemWithName:value:") {
        std::string name;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
        frame.generalPurpose[0] =
            createQueryItemObject(std::move(name), frame.generalPurpose[3]);
        return core::Status::ok();
    }
    if (kind == ObjectKind::Formatter) {
        if (selector == "stringFromByteCount:countStyle:") {
            const uint64_t count = frame.generalPurpose[2];
            frame.generalPurpose[0] = createString(
                std::to_string(count) + " bytes");
            return core::Status::ok();
        }
        if (selector == "localizedStringByJoiningStrings:") {
            std::vector<uint64_t> strings;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(frame.generalPurpose[2]);
                    found != state().objects.end() &&
                    (found->second.kind == ObjectKind::Array ||
                     found->second.kind == ObjectKind::Set)) {
                    strings = found->second.values;
                }
            }
            std::string joined;
            for (size_t index = 0; index < strings.size(); ++index) {
                if (index != 0) joined += ", ";
                std::string part;
                (void)win32FoundationStringValue(frame, strings[index], part);
                joined += part;
            }
            frame.generalPurpose[0] = createString(std::move(joined));
            return core::Status::ok();
        }
        if (selector == "localizedStringFromNumber:numberStyle:") {
            std::string text;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(frame.generalPurpose[2]);
                    found != state().objects.end()) {
                    text = found->second.text;
                }
            }
            if (text.empty()) {
                text = std::to_string(static_cast<int64_t>(
                    frame.generalPurpose[2]));
            }
            frame.generalPurpose[0] = createString(std::move(text));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Progress) {
        if (selector == "progressWithTotalUnitCount:" ||
            selector == "discreteProgressWithTotalUnitCount:" ||
            selector == "progressWithTotalUnitCount:parent:pendingUnitCount:") {
            frame.generalPurpose[0] = createProgressObject(
                static_cast<int64_t>(frame.generalPurpose[2]));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Task &&
        (selector == "launchedTaskWithLaunchPath:arguments:" ||
         selector == "taskWithLaunchPath:arguments:")) {
        std::string path;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], path);
        std::vector<uint64_t> arguments;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[3]);
                found != state().objects.end() &&
                (found->second.kind == ObjectKind::Array ||
                 found->second.kind == ObjectKind::Set)) {
                arguments = found->second.values;
            }
        }
        frame.generalPurpose[0] =
            createTaskObject(std::move(path), std::move(arguments));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Pipe && selector == "pipe") {
        frame.generalPurpose[0] = createPipeObject();
        return core::Status::ok();
    }
    if (kind == ObjectKind::Stream) {
        auto dataFromToken = [&](uint64_t token, std::string& bytes) {
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(token);
            if (found != state().objects.end() &&
                found->second.kind == ObjectKind::Data) {
                bytes = found->second.text;
                return true;
            }
            return false;
        };
        if (selector == "inputStreamWithData:") {
            std::string bytes;
            (void)dataFromToken(frame.generalPurpose[2], bytes);
            frame.generalPurpose[0] = createStreamObject(
                state().nsInputStreamClass, true, std::move(bytes));
            return core::Status::ok();
        }
        if (selector == "inputStreamWithFileAtPath:" ||
            selector == "inputStreamWithURL:") {
            const std::string path =
                foundationPathArgument(frame, frame.generalPurpose[2]);
            std::string bytes;
            if (readFoundationFileData(path, bytes) !=
                FoundationFileReadResult::Ok) {
                bytes.clear();
            }
            frame.generalPurpose[0] = createStreamObject(
                state().nsInputStreamClass, true, std::move(bytes));
            return core::Status::ok();
        }
        if (selector == "outputStreamToMemory" ||
            selector == "outputStreamToBuffer:capacity:" ||
            selector == "outputStreamToFileAtPath:append:" ||
            selector == "outputStreamWithURL:append:") {
            frame.generalPurpose[0] = createStreamObject(
                state().nsOutputStreamClass, false);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::XMLNode) {
        auto makeNode = [&](void* cls, uint64_t stringToken) {
            std::string value;
            if (stringToken != 0) {
                (void)win32FoundationStringValue(frame, stringToken, value);
            }
            return createXMLNodeObject(cls, std::move(value));
        };
        if (selector == "elementWithName:" ||
            selector == "elementWithName:stringValue:" ||
            selector == "elementWithName:URI:" ||
            selector == "attributeWithName:stringValue:" ||
            selector == "commentWithStringValue:" ||
            selector == "textWithStringValue:" ||
            selector == "processingInstructionWithName:stringValue:" ||
            selector == "namespaceWithName:stringValue:") {
            const uint64_t valueToken = selector == "elementWithName:"
                ? 0 : frame.generalPurpose[3];
            frame.generalPurpose[0] =
                makeNode(state().nsXMLElementClass, valueToken);
            return core::Status::ok();
        }
        if (selector == "documentWithRootElement:") {
            frame.generalPurpose[0] =
                createXMLNodeObject(state().nsXMLDocumentClass);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::XMLParser) {
        if (selector == "parserWithStream:") {
            frame.generalPurpose[0] = createKindTokenObject(
                state().nsXMLParserClass, ObjectKind::XMLParser);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::URLRequest) {
        if (selector == "requestWithURL:" ||
            selector == "requestWithURL:cachePolicy:timeoutInterval:") {
            frame.generalPurpose[0] = createURLRequestObject(
                state().nsURLRequestClass, frame.generalPurpose[2]);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::URLSession) {
        if (selector == "sharedSession") {
            frame.generalPurpose[0] = createKindTokenObject(
                state().nsURLSessionClass, ObjectKind::URLSession);
            return core::Status::ok();
        }
        if (selector == "sessionWithConfiguration:" ||
            selector == "sessionWithConfiguration:delegate:delegateQueue:") {
            frame.generalPurpose[0] = createKindTokenObject(
                state().nsURLSessionClass, ObjectKind::URLSession);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::URLSessionConfiguration) {
        if (selector == "defaultSessionConfiguration" ||
            selector == "ephemeralSessionConfiguration") {
            frame.generalPurpose[0] = createKindTokenObject(
                state().nsURLSessionConfigurationClass,
                ObjectKind::URLSessionConfiguration);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::HTTPCookie) {
        if (selector == "cookieWithProperties:") {
            const uint64_t token = createKindTokenObject(
                state().nsHTTPCookieClass, ObjectKind::HTTPCookie);
            if (token != 0) {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(token);
                    found != state().objects.end()) {
                    found->second.pointerValue = frame.generalPurpose[2];
                }
            }
            frame.generalPurpose[0] = token;
            return core::Status::ok();
        }
        if (selector == "requestHeaderFieldsWithCookies:") {
            std::vector<uint64_t> cookies;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(frame.generalPurpose[2]);
                    found != state().objects.end() &&
                    (found->second.kind == ObjectKind::Array ||
                     found->second.kind == ObjectKind::Set)) {
                    cookies = found->second.values;
                }
            }
            std::string header;
            for (size_t index = 0; index < cookies.size(); ++index) {
                if (index != 0) header += "; ";
                uint64_t properties = 0;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(cookies[index]);
                    if (found != state().objects.end()) {
                        properties = found->second.pointerValue;
                    }
                }
                uint64_t name = 0;
                uint64_t value = 0;
                if (properties != 0) {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(properties);
                    if (found != state().objects.end()) {
                        const auto nameIt = found->second.keyedValues.find("Name");
                        if (nameIt != found->second.keyedValues.end()) {
                            name = nameIt->second;
                        }
                        const auto valueIt = found->second.keyedValues.find("Value");
                        if (valueIt != found->second.keyedValues.end()) {
                            value = valueIt->second;
                        }
                    }
                }
                std::string nameText;
                std::string valueText;
                (void)win32FoundationStringValue(frame, name, nameText);
                (void)win32FoundationStringValue(frame, value, valueText);
                header += nameText + "=" + valueText;
            }
            std::unordered_map<std::string, uint64_t> headers;
            headers["Cookie"] = createString(std::move(header));
            frame.generalPurpose[0] = createDictionary(std::move(headers));
            return core::Status::ok();
        }
        if (selector == "cookiesWithResponseHeaderFields:forURL:") {
            frame.generalPurpose[0] = createArray({});
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::JSONSerialization) {
        if (selector == "JSONObjectWithData:options:error:") {
            std::string bytes;
            bool found = false;
            {
                std::lock_guard lock(state().mutex);
                const auto entry = state().objects.find(frame.generalPurpose[2]);
                if (entry != state().objects.end() &&
                    (entry->second.kind == ObjectKind::Data ||
                     entry->second.kind == ObjectKind::String)) {
                    bytes = entry->second.text;
                    found = true;
                }
            }
            if (!found) {
                found = win32FoundationStringValue(
                    frame, frame.generalPurpose[2], bytes);
            }
            uint64_t object = 0;
            bool parsed = false;
            if (found) {
                JsonParser parser(bytes);
                parsed = parser.parse(object) && object != 0;
            }
            if (!parsed) {
                frame.generalPurpose[0] = 0;
                writeFoundationGuestErrorToken(
                    frame, frame.generalPurpose[4], 3840);
            } else {
                clearFoundationGuestErrorPointer(
                    frame, frame.generalPurpose[4]);
                frame.generalPurpose[0] = object;
            }
            return core::Status::ok();
        }
        if (selector == "dataWithJSONObject:options:error:") {
            const uint64_t object = frame.generalPurpose[2];
            const uint64_t errorPointer = frame.generalPurpose[4];
            std::string serialized;
            const bool valid = jsonValueIsValid(object, 0) &&
                serializeJsonValue(object, serialized, 0);
            if (!valid) {
                frame.generalPurpose[0] = 0;
                writeFoundationGuestErrorToken(frame, errorPointer, 3840);
                return core::Status::ok();
            }
            const uint64_t data = createDataObject(std::move(serialized));
            if (data == 0) {
                frame.generalPurpose[0] = 0;
                writeFoundationGuestErrorToken(frame, errorPointer, 3840);
                return core::Status::ok();
            }
            clearFoundationGuestErrorPointer(frame, errorPointer);
            frame.generalPurpose[0] = data;
            return core::Status::ok();
        }
        if (selector == "isValidJSONObject:") {
            frame.generalPurpose[0] =
                jsonValueIsValid(frame.generalPurpose[2], 0) ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "JSONObjectWithStream:options:error:") {
            frame.generalPurpose[0] = 0;
            writeFoundationGuestErrorToken(
                frame, frame.generalPurpose[4], 3840);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::UUID && selector == "UUID") {
        frame.generalPurpose[0] = createUUIDObject();
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSUUID allocation failed");
    }
    if (kind == ObjectKind::SortDescriptor) {
        if (selector == "sortDescriptorWithKey:ascending:" ||
            selector == "sortDescriptorWithKey:ascending:selector:") {
            std::string key;
            if (frame.generalPurpose[2] != 0) {
                (void)win32FoundationStringValue(
                    frame, frame.generalPurpose[2], key);
            }
            const uint64_t selectorToken =
                selector == "sortDescriptorWithKey:ascending:selector:"
                    ? frame.generalPurpose[4]
                    : objc::internSelector("compare:");
            frame.generalPurpose[0] = createSortDescriptorObject(
                std::move(key), frame.generalPurpose[3] != 0, selectorToken);
            return frame.generalPurpose[0] != 0
                ? core::Status::ok()
                : core::Status::error(core::StatusCode::InternalError,
                                      "NSSortDescriptor allocation failed");
        }
    }
    if (kind == ObjectKind::Predicate) {
        if (selector == "predicateWithFormat:") {
            std::string format;
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], format);
            frame.generalPurpose[0] = createPredicateObject(
                format, collectPredicateStackArguments(frame, format));
            return frame.generalPurpose[0] != 0
                ? core::Status::ok()
                : core::Status::error(core::StatusCode::InternalError,
                                      "NSPredicate allocation failed");
        }
        if (selector == "predicateWithFormat:argumentArray:") {
            std::string format;
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], format);
            std::vector<uint64_t> arguments;
            (void)copyArrayPayloadValues(frame.generalPurpose[3], arguments);
            frame.generalPurpose[0] = createPredicateObject(
                std::move(format), std::move(arguments));
            return frame.generalPurpose[0] != 0
                ? core::Status::ok()
                : core::Status::error(core::StatusCode::InternalError,
                                      "NSPredicate allocation failed");
        }
        if (selector == "predicateWithFormat:arguments:") {
            std::string format;
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], format);
            frame.generalPurpose[0] =
                createPredicateObject(std::move(format), {});
            return core::Status::ok();
        }
        if (selector == "predicateWithValue:") {
            frame.generalPurpose[0] = createPredicateObject(
                frame.generalPurpose[2] != 0 ? "TRUEPREDICATE"
                                             : "FALSEPREDICATE",
                {});
            return core::Status::ok();
        }
        if (selector == "predicateWithBlock:") {
            frame.generalPurpose[0] =
                createPredicateBlockObject(frame.generalPurpose[2]);
            return core::Status::ok();
        }
        if (selector == "andPredicateWithSubpredicates:" ||
            selector == "orPredicateWithSubpredicates:") {
            std::vector<uint64_t> subpredicates;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(frame.generalPurpose[2]);
                    found != state().objects.end() &&
                    (found->second.kind == ObjectKind::Array ||
                     found->second.kind == ObjectKind::Set)) {
                    subpredicates = found->second.values;
                }
            }
            frame.generalPurpose[0] = createCompoundPredicateObject(
                selector == "andPredicateWithSubpredicates:" ? "__AND__"
                                                              : "__OR__",
                std::move(subpredicates));
            return core::Status::ok();
        }
        if (selector == "notPredicateWithSubpredicate:") {
            std::vector<uint64_t> subpredicates;
            if (frame.generalPurpose[2] != 0) {
                subpredicates.push_back(frame.generalPurpose[2]);
            }
            frame.generalPurpose[0] = createCompoundPredicateObject(
                "__NOT__", std::move(subpredicates));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::MethodSignature) {
        if (selector == "signatureWithObjCTypes:") {
            std::string types;
            const auto status = readGuestCString(
                frame, frame.generalPurpose[2], types,
                "NSMethodSignature types");
            if (!status) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] =
                createMethodSignatureObject(std::move(types));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Invocation &&
        selector == "invocationWithMethodSignature:") {
        frame.generalPurpose[0] =
            createInvocationObject(frame.generalPurpose[2]);
        return core::Status::ok();
    }
    if (kind == ObjectKind::HashTable) {
        if (selector == "hashTableWithOptions:" ||
            selector == "hashTableWithOptions:capacity:" ||
            selector == "weakObjectsHashTable") {
            const uint64_t token = createHashTableObject();
            if (token != 0 && selector == "hashTableWithOptions:") {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(token);
                    found != state().objects.end()) {
                    found->second.integerValue =
                        static_cast<int64_t>(frame.generalPurpose[2]);
                }
            }
            frame.generalPurpose[0] = token;
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Operation) {
        if (selector == "blockOperationWithBlock:" ||
            selector == "operationWithBlock:") {
            frame.generalPurpose[0] = createOperationObject(
                true, frame.generalPurpose[2]);
            return frame.generalPurpose[0] != 0
                ? core::Status::ok()
                : core::Status::error(core::StatusCode::InternalError,
                                      "NSBlockOperation allocation failed");
        }
    }
    if (kind == ObjectKind::FileWrapper &&
        (selector == "fileWrapperWithURL:options:error:" ||
         selector == "fileWrapperWithURL:options:error:byAccessor:")) {
        const uint64_t wrapper = createFileWrapperObject();
        if (wrapper == 0) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::string path = foundationPathArgument(frame, frame.generalPurpose[2]);
        std::string bytes;
        if (path.empty() ||
            readFoundationFileData(path, bytes) != FoundationFileReadResult::Ok) {
            if (selector == "fileWrapperWithURL:options:error:" &&
                frame.generalPurpose[4] != 0) {
                writeFoundationGuestErrorToken(frame, frame.generalPurpose[4], 260);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(wrapper);
            found != state().objects.end()) {
            found->second.text = path;
            found->second.valueBytes = std::move(bytes);
        }
        if (selector == "fileWrapperWithURL:options:error:" &&
            frame.generalPurpose[4] != 0) {
            clearFoundationGuestErrorPointer(frame, frame.generalPurpose[4]);
        }
        frame.generalPurpose[0] = wrapper;
        return core::Status::ok();
    }
    if (kind == ObjectKind::PointerArray &&
        (selector == "pointerArrayWithOptions:" ||
         selector == "pointerArrayWithPointerFunctions:" ||
         selector == "strongObjectsPointerArray" ||
         selector == "weakObjectsPointerArray" ||
         selector == "pointerArrayWithStrongObjects" ||
         selector == "pointerArrayWithWeakObjects")) {
        const uint64_t token = createPointerArrayObject(
            {}, selector.find("Strong") != std::string_view::npos || selector == "strongObjectsPointerArray");
        frame.generalPurpose[0] = token;
        return token != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSPointerArray allocation failed");
    }
    if (kind == ObjectKind::FileCoordinator &&
        (selector ==
             "coordinateReadingItemAtURL:options:error:byAccessor:" ||
         selector ==
             "coordinateWritingItemAtURL:options:error:byAccessor:")) {
        const uint64_t url = frame.generalPurpose[2];
        const uint64_t errorPointer = frame.generalPurpose[4];
        const uint64_t block = frame.generalPurpose[5];
        clearFoundationGuestErrorPointer(frame, errorPointer);
        frame.generalPurpose[0] = 0;
        if (block == 0) return core::Status::ok();
        std::array<uint64_t, 8> arguments{};
        arguments[0] = url;
        uint64_t ignored = 0;
        return invokeFoundationGuestBlock(frame, block, arguments, 1, ignored);
    }
    if (kind == ObjectKind::PropertyListSerialization) {
        if (selector == "propertyListWithData:options:format:error:") {
            std::string bytes;
            bool foundData = false;
            {
                std::lock_guard lock(state().mutex);
                if (const auto entry =
                        state().objects.find(frame.generalPurpose[2]);
                    entry != state().objects.end() &&
                    entry->second.kind == ObjectKind::Data) {
                    bytes = entry->second.text;
                    foundData = true;
                }
            }
            core::PropertyListValue parsed;
            std::int64_t format = 0;
            const bool parsedOk = foundData &&
                parseFoundationPropertyListData(bytes, parsed, format);
            const uint64_t object = parsedOk
                ? createFoundationObjectFromPlist(parsed) : 0;
            if (traceFoundationPlugin()) {
                std::fprintf(stderr, "[MosaicPlugin] propertyListWithData bytes=%zu foundData=%d parsed=%d format=%lld object=%d dict=%d\n",
                             bytes.size(), foundData ? 1 : 0, parsedOk ? 1 : 0,
                             static_cast<long long>(format), object != 0 ? 1 : 0,
                             parsed.dictionary() != nullptr ? 1 : 0);
                if (const auto* dict = parsed.dictionary()) {
                    std::fprintf(stderr, "[MosaicPlugin]  plist keys=%zu first=%s\n",
                                 dict->size(),
                                 dict->empty() ? "" : dict->begin()->first.c_str());
                }
            }
            if (!parsedOk || object == 0) {
                frame.generalPurpose[0] = 0;
                if (frame.generalPurpose[4] != 0) {
                    writeGuestPointerValue(frame, frame.generalPurpose[4], 0);
                }
                writeFoundationGuestErrorToken(
                    frame, frame.generalPurpose[5], 3840);
                return core::Status::ok();
            }
            if (frame.generalPurpose[4] != 0) {
                writeGuestPointerValue(frame, frame.generalPurpose[4],
                                       static_cast<uint64_t>(format));
            }
            clearFoundationGuestErrorPointer(frame, frame.generalPurpose[5]);
            frame.generalPurpose[0] = object;
            return core::Status::ok();
        }
        if (selector == "dataWithPropertyList:format:options:error:") {
            std::string xml;
            const bool serialized = serializeFoundationXmlPlist(
                frame, frame.generalPurpose[2], xml);
            const uint64_t data = serialized
                ? createDataObject(std::move(xml)) : 0;
            if (data == 0) {
                frame.generalPurpose[0] = 0;
                writeFoundationGuestErrorToken(
                    frame, frame.generalPurpose[5], 3850);
                return core::Status::ok();
            }
            clearFoundationGuestErrorPointer(frame, frame.generalPurpose[5]);
            frame.generalPurpose[0] = data;
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Scanner) {
        if (selector == "scannerWithString:" ||
            selector == "localizedScannerWithString:") {
            std::string text;
            if (win32FoundationStringValue(frame, frame.generalPurpose[2],
                                           text)) {
                frame.generalPurpose[0] =
                    createScannerObject(std::move(text));
            } else {
                frame.generalPurpose[0] = 0;
            }
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Exception) {
        if (selector == "exceptionWithName:reason:userInfo:") {
            std::string name;
            std::string reason;
            if (frame.generalPurpose[2] != 0) {
                (void)win32FoundationStringValue(
                    frame, frame.generalPurpose[2], name);
            }
            if (frame.generalPurpose[3] != 0) {
                (void)win32FoundationStringValue(
                    frame, frame.generalPurpose[3], reason);
            }
            frame.generalPurpose[0] = createExceptionObject(
                std::move(name), std::move(reason),
                frame.generalPurpose[4]);
            return core::Status::ok();
        }
        if (selector == "raise:format:" ||
            selector == "raise:format:arguments:") {
            std::string name;
            std::string reason;
            if (frame.generalPurpose[2] != 0) {
                (void)win32FoundationStringValue(
                    frame, frame.generalPurpose[2], name);
            }
            if (frame.generalPurpose[3] != 0) {
                (void)win32FoundationStringValue(
                    frame, frame.generalPurpose[3], reason);
            }
            // Variadic arguments are intentionally ignored; preserve the
            // format text as the exception reason without unwinding.
            frame.generalPurpose[0] = createExceptionObject(
                std::move(name), std::move(reason), 0);
            return core::Status::ok();
        }
        if (selector == "raise") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::String &&
        (selector == "stringWithContentsOfFile:encoding:error:" ||
         selector == "stringWithContentsOfFile:usedEncoding:error:" ||
         selector == "stringWithContentsOfURL:encoding:error:" ||
         selector == "stringWithContentsOfURL:usedEncoding:error:" ||
         selector == "stringWithContentsOfFile:" ||
         selector == "stringWithContentsOfURL:")) {
        const std::string path =
            foundationPathArgument(frame, frame.generalPurpose[2]);
        uint64_t requestedEncoding = 4;
        uint64_t encodingPointer = 0;
        uint64_t errorPointer = 0;
        if (selector.ends_with("usedEncoding:error:")) {
            requestedEncoding = 0;
            encodingPointer = frame.generalPurpose[3];
            errorPointer = frame.generalPurpose[4];
        } else if (selector.ends_with("encoding:error:")) {
            requestedEncoding = frame.generalPurpose[3];
            errorPointer = frame.generalPurpose[4];
        }
        std::string bytes;
        const auto readResult = readFoundationFileData(path, bytes);
        if (readResult != FoundationFileReadResult::Ok) {
            if (errorPointer != 0) {
                writeFoundationGuestErrorToken(
                    frame, errorPointer,
                    readResult == FoundationFileReadResult::NotFound ? 260 : 256);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::string text;
        uint64_t usedEncoding = requestedEncoding;
        if (!decodeFoundationStringBytes(
                bytes, requestedEncoding, text, usedEncoding)) {
            if (errorPointer != 0) {
                writeFoundationGuestErrorToken(frame, errorPointer, 261);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (encodingPointer != 0) {
            writeGuestPointerValue(frame, encodingPointer, usedEncoding);
        }
        if (errorPointer != 0) clearFoundationGuestErrorPointer(frame, errorPointer);
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    if (kind == ObjectKind::String &&
        (selector == "stringWithUTF8String:" ||
         selector == "stringWithCString:encoding:" ||
         selector == "stringWithCString:")) {
        std::string text;
        auto status = readGuestCString(frame, frame.generalPurpose[2], text,
                                       "NSString UTF-8 input");
        if (!status) return status;
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    if (kind == ObjectKind::String &&
        (selector == "string" || selector == "stringWithCapacity:")) {
        frame.generalPurpose[0] = createString(
            {}, classToken == reinterpret_cast<uint64_t>(state().nsMutableStringClass));
        return core::Status::ok();
    }
    if (kind == ObjectKind::String &&
        (selector == "stringWithCharacters:length:" ||
         selector == "stringWithCharacters:length:freeWhenDone:")) {
        const uint64_t address = frame.generalPurpose[2];
        const uint64_t length = frame.generalPurpose[3];
        if (length > (1U << 24)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (length == 0) {
            frame.generalPurpose[0] = createString({});
            return core::Status::ok();
        }
        const auto* bytes = readableGuestBytes(
            frame, address, static_cast<size_t>(length * 2U));
        if (bytes == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createString(
            utf16LeToUtf8(bytes, static_cast<size_t>(length)));
        return core::Status::ok();
    }
    if (kind == ObjectKind::String &&
        (selector == "stringWithBytes:length:encoding:" ||
         selector == "stringWithBytes:length:")) {
        const uint64_t bytesAddress = frame.generalPurpose[2];
        const uint64_t length = frame.generalPurpose[3];
        const uint64_t encoding =
            selector == "stringWithBytes:length:" ? 4U : frame.generalPurpose[4];
        if (length > (1U << 24) || (encoding != 1U && encoding != 4U)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const bool noCopy =
            selector == "initWithBytesNoCopy:length:encoding:freeWhenDone:" ||
            selector == "initWithBytesNoCopy:length:";
        const bool freeSource =
            noCopy &&
            (selector == "initWithBytesNoCopy:length:" ||
             frame.generalPurpose[5] != 0);
        if (length == 0) {
            frame.generalPurpose[0] = createString({});
            if (freeSource) releaseGuestNoCopyBuffer(bytesAddress);
            return core::Status::ok();
        }
        const auto* bytes = readableGuestBytes(
            frame, bytesAddress, static_cast<size_t>(length));
        if (bytes == nullptr) {
            if (freeSource) releaseGuestNoCopyBuffer(bytesAddress);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createString(std::string(
            reinterpret_cast<const char*>(bytes), static_cast<size_t>(length)));
        if (freeSource) releaseGuestNoCopyBuffer(bytesAddress);
        return core::Status::ok();
    }
    if (kind == ObjectKind::String &&
        selector == "stringWithFileSystemRepresentation:length:") {
        const uint64_t address = frame.generalPurpose[2];
        const uint64_t length = frame.generalPurpose[3];
        if (length > (1U << 24)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (length == 0) {
            frame.generalPurpose[0] = createString({});
            return core::Status::ok();
        }
        const auto* bytes = readableGuestBytes(
            frame, address, static_cast<size_t>(length));
        if (bytes == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createString(std::string(
            reinterpret_cast<const char*>(bytes), static_cast<size_t>(length)));
        return core::Status::ok();
    }
    if (kind == ObjectKind::String && selector == "stringWithFormat:") {
        std::string format;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], format);
        frame.generalPurpose[0] = createString(formatStringWithGuestStackArguments(
            frame, format, frame.stackPointer));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array &&
        (selector == "array" || selector == "arrayWithCapacity:")) {
        frame.generalPurpose[0] = createArray(
            {}, classToken == reinterpret_cast<uint64_t>(state().nsMutableArrayClass));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array && selector == "arrayWithObject:") {
        frame.generalPurpose[0] = createArray(
            {frame.generalPurpose[2]},
            classToken == reinterpret_cast<uint64_t>(state().nsMutableArrayClass));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array && selector == "arrayWithObjects:count:") {
        const uint64_t objectsAddress = frame.generalPurpose[2];
        const uint64_t count = frame.generalPurpose[3];
        std::vector<uint64_t> values;
        if (count <= (1U << 20) && objectsAddress != 0 && count != 0) {
            const auto* bytes = readableGuestBytes(
                frame, objectsAddress,
                static_cast<size_t>(count) * sizeof(uint64_t));
            if (bytes != nullptr) {
                values.resize(static_cast<size_t>(count));
                std::memcpy(values.data(), bytes, values.size() * sizeof(uint64_t));
            }
        }
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array && selector == "arrayWithObjects:") {
        std::vector<uint64_t> values;
        if (const uint64_t first = frame.generalPurpose[2]; first != 0) {
            values.push_back(first);
            for (size_t slot = 0; values.size() < (1U << 20); ++slot) {
                uint64_t next = 0;
                if (!readFoundationStackSlot(frame, slot, next) || next == 0)
                    break;
                values.push_back(next);
            }
        }
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array && selector == "arrayWithArray:") {
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() && found->second.kind == ObjectKind::Array) {
                values = found->second.values;
            }
        }
        frame.generalPurpose[0] = createArray(
            std::move(values),
            classToken == reinterpret_cast<uint64_t>(state().nsMutableArrayClass));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Array &&
        (selector == "arrayWithContentsOfFile:" ||
         selector == "arrayWithContentsOfURL:")) {
        const std::string path =
            foundationPathArgument(frame, frame.generalPurpose[2]);
        const uint64_t parsed = path.empty()
            ? 0 : readFoundationPlistObject(path, false);
        std::vector<uint64_t> values;
        if (parsed != 0) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(parsed);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                values = found->second.values;
            }
        }
        frame.generalPurpose[0] = parsed == 0
            ? 0 : createArray(std::move(values),
                              classToken ==
                                  reinterpret_cast<uint64_t>(
                                      state().nsMutableArrayClass));
        return core::Status::ok();
    }
    if (kind == ObjectKind::IndexSet &&
        (selector == "indexSet" || selector == "indexSetWithIndex:" ||
         selector == "indexSetWithIndexesInRange:")) {
        std::vector<uint64_t> indices;
        if (selector == "indexSetWithIndex:") {
            indices.push_back(frame.generalPurpose[2]);
        } else if (selector == "indexSetWithIndexesInRange:") {
            const uint64_t location = frame.generalPurpose[2];
            const uint64_t length = frame.generalPurpose[3];
            if (location <= (1U << 24) && length <= (1U << 20)) {
                for (uint64_t index = 0; index < length; ++index) {
                    indices.push_back(location + index);
                }
            }
        }
        frame.generalPurpose[0] = createIndexSet(
            std::move(indices),
            classToken == reinterpret_cast<uint64_t>(state().nsMutableIndexSetClass));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Set &&
        (selector == "set" || selector == "setWithCapacity:" ||
         selector == "setWithArray:" || selector == "setWithSet:" ||
         selector == "orderedSet" || selector == "orderedSetWithCapacity:")) {
        const bool ordered = selector.starts_with("orderedSet");
        const bool countedSet =
            classToken == reinterpret_cast<uint64_t>(state().nsCountedSetClass);
        const bool mutableSet =
            countedSet ||
            classToken == reinterpret_cast<uint64_t>(state().nsMutableSetClass) ||
            classToken == reinterpret_cast<uint64_t>(state().nsMutableOrderedSetClass);
        std::vector<uint64_t> values;
        if (selector == "setWithArray:" || selector == "setWithSet:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                (found->second.kind == ObjectKind::Array ||
                 found->second.kind == ObjectKind::Set)) {
                values = found->second.values;
            }
        }
        if (traceFoundationPlugin() && (selector == "setWithArray:" || selector == "setWithSet:")) {
            std::fprintf(stderr, "[MosaicPlugin] %s inputCount=%zu\n",
                         std::string(selector).c_str(), values.size());
        }
        frame.generalPurpose[0] = createSet(
            std::move(values), mutableSet, ordered, countedSet, &frame);
        if (traceFoundationPlugin() && (selector == "setWithArray:" || selector == "setWithSet:")) {
            size_t resultCount = 0;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(frame.generalPurpose[0]);
                    found != state().objects.end()) {
                    resultCount = found->second.values.size();
                }
            }
            std::fprintf(stderr, "[MosaicPlugin] %s resultCount=%zu\n",
                         std::string(selector).c_str(), resultCount);
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::Set &&
        (selector == "setWithObject:" || selector == "orderedSetWithObject:")) {
        const bool ordered = selector.starts_with("orderedSet");
        const bool countedSet =
            classToken == reinterpret_cast<uint64_t>(state().nsCountedSetClass);
        const bool mutableSet =
            countedSet ||
            classToken == reinterpret_cast<uint64_t>(state().nsMutableSetClass) ||
            classToken == reinterpret_cast<uint64_t>(state().nsMutableOrderedSetClass);
        frame.generalPurpose[0] = createSet(
            {frame.generalPurpose[2]}, mutableSet, ordered, countedSet, &frame);
        return core::Status::ok();
    }
    if (kind == ObjectKind::Set &&
        (selector == "setWithObjects:count:" ||
         selector == "orderedSetWithObjects:count:")) {
        const uint64_t objectsAddress = frame.generalPurpose[2];
        const uint64_t count = frame.generalPurpose[3];
        std::vector<uint64_t> values;
        if (count <= (1U << 20) && objectsAddress != 0 && count != 0) {
            const auto* bytes = readableGuestBytes(
                frame, objectsAddress,
                static_cast<size_t>(count) * sizeof(uint64_t));
            if (bytes != nullptr) {
                values.resize(static_cast<size_t>(count));
                std::memcpy(values.data(), bytes,
                            values.size() * sizeof(uint64_t));
            }
        }
        const bool ordered = selector.starts_with("orderedSet");
        const bool countedSet =
            classToken == reinterpret_cast<uint64_t>(state().nsCountedSetClass);
        frame.generalPurpose[0] = createSet(
            std::move(values), countedSet, ordered, countedSet, &frame);
        return core::Status::ok();
    }
    if (kind == ObjectKind::Set &&
        (selector == "setWithObjects:" || selector == "orderedSetWithObjects:")) {
        std::vector<uint64_t> values;
        if (const uint64_t first = frame.generalPurpose[2]; first != 0) {
            values.push_back(first);
            for (size_t slot = 0; values.size() < (1U << 20); ++slot) {
                uint64_t next = 0;
                if (!readFoundationStackSlot(frame, slot, next) || next == 0)
                    break;
                values.push_back(next);
            }
        }
        const bool ordered = selector.starts_with("orderedSet");
        frame.generalPurpose[0] = createSet(std::move(values), false, ordered,
                                            false, &frame);
        return core::Status::ok();
    }
    if (kind == ObjectKind::Set &&
        (selector == "setWithArray:" || selector == "setWithSet:" ||
         selector == "orderedSetWithArray:" ||
         selector == "orderedSetWithOrderedSet:" ||
         selector == "orderedSetWithSet:")) {
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                (found->second.kind == ObjectKind::Array ||
                 found->second.kind == ObjectKind::Set)) {
                values = found->second.values;
            }
        }
        const bool ordered = selector.starts_with("orderedSet");
        frame.generalPurpose[0] = createSet(std::move(values), false, ordered,
                                            false, &frame);
        return core::Status::ok();
    }
    if (kind == ObjectKind::Dictionary &&
        selector == "dictionaryWithObject:forKey:") {
        std::string key;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[3], key);
        std::unordered_map<std::string, uint64_t> values;
        if (!key.empty()) values.emplace(std::move(key), frame.generalPurpose[2]);
        frame.generalPurpose[0] = createDictionary(std::move(values));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Dictionary &&
        selector == "dictionaryWithObjectsAndKeys:") {
        std::unordered_map<std::string, uint64_t> values;
        uint64_t objectToken = frame.generalPurpose[2];
        for (size_t slot = 0;
             objectToken != 0 && values.size() < (1U << 20); ++slot) {
            uint64_t keyToken = 0;
            if (!readFoundationStackSlot(frame, slot, keyToken)) break;
            if (keyToken == 0) break;
            std::string key;
            if (win32FoundationStringValue(frame, keyToken, key)) {
                values.insert_or_assign(std::move(key), objectToken);
            }
            uint64_t nextObject = 0;
            if (!readFoundationStackSlot(frame, ++slot, nextObject)) break;
            objectToken = nextObject;
        }
        frame.generalPurpose[0] = createDictionary(std::move(values));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Dictionary &&
        selector == "dictionaryWithObjects:forKeys:") {
        std::vector<uint64_t> objectValues;
        std::vector<uint64_t> keyValues;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                objectValues = found->second.values;
            }
            if (const auto found = state().objects.find(frame.generalPurpose[3]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                keyValues = found->second.values;
            }
        }
        std::unordered_map<std::string, uint64_t> values;
        if (keyValues.size() == objectValues.size()) {
            for (size_t index = 0; index < keyValues.size(); ++index) {
                std::string key;
                if (win32FoundationStringValue(frame, keyValues[index], key)) {
                    values.insert_or_assign(std::move(key), objectValues[index]);
                }
            }
        }
        frame.generalPurpose[0] = createDictionary(
            std::move(values),
            classToken == reinterpret_cast<uint64_t>(
                state().nsMutableDictionaryClass));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Dictionary &&
        selector == "dictionaryWithObjects:forKeys:count:") {
        const uint64_t objectsAddress = frame.generalPurpose[2];
        const uint64_t keysAddress = frame.generalPurpose[3];
        const uint64_t count = frame.generalPurpose[4];
        std::unordered_map<std::string, uint64_t> values;
        if (count <= (1ULL << 20) && objectsAddress != 0 && keysAddress != 0) {
            const auto* objectBytes = readableGuestBytes(
                frame, objectsAddress, static_cast<size_t>(count * sizeof(uint64_t)));
            const auto* keyBytes = readableGuestBytes(
                frame, keysAddress, static_cast<size_t>(count * sizeof(uint64_t)));
            if (objectBytes != nullptr && keyBytes != nullptr) {
                for (uint64_t index = 0; index < count; ++index) {
                    uint64_t keyToken = 0;
                    uint64_t valueToken = 0;
                    std::memcpy(&keyToken, keyBytes + index * sizeof(uint64_t),
                                sizeof(keyToken));
                    std::memcpy(&valueToken, objectBytes + index * sizeof(uint64_t),
                                sizeof(valueToken));
                    std::string key;
                    if (win32FoundationStringValue(frame, keyToken, key)) {
                        values.insert_or_assign(std::move(key), valueToken);
                    }
                }
            }
        }
        frame.generalPurpose[0] = createDictionary(
            std::move(values),
            classToken == reinterpret_cast<uint64_t>(state().nsMutableDictionaryClass));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Dictionary &&
        (selector == "dictionary" || selector == "dictionaryWithCapacity:" ||
         selector == "dictionaryWithDictionary:" ||
         selector == "dictionaryWithContentsOfURL:" ||
         selector == "dictionaryWithContentsOfURL:error:" ||
         selector == "dictionaryWithContentsOfFile:" ||
         selector == "dictionaryWithContentsOfFile:error:")) {
        std::unordered_map<std::string, uint64_t> values;
        if (selector == "dictionaryWithDictionary:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Dictionary) {
                values = found->second.keyedValues;
            }
        }
        if (selector == "dictionaryWithContentsOfURL:error:" ||
            selector == "dictionaryWithContentsOfFile:error:" ||
            selector == "dictionaryWithContentsOfURL:" ||
            selector == "dictionaryWithContentsOfFile:") {
            const std::string path =
                foundationPathArgument(frame, frame.generalPurpose[2]);
            const uint64_t parsed = path.empty()
                ? 0 : readFoundationPlistObject(path, true);
            if (selector == "dictionaryWithContentsOfURL:error:" ||
                selector == "dictionaryWithContentsOfFile:error:") {
                const uint64_t errorPointer = frame.generalPurpose[3];
                if (parsed != 0) {
                    clearFoundationGuestErrorPointer(frame, errorPointer);
                } else {
                    std::error_code existsError;
                    const bool exists = !path.empty() &&
                        std::filesystem::exists(
                            std::filesystem::path(
                                hostPathForFoundationPath(path)),
                            existsError);
                    writeFoundationGuestErrorToken(
                        frame, errorPointer, exists ? 3840 : 260);
                }
            }
            frame.generalPurpose[0] = parsed;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createDictionary(
            std::move(values),
            classToken == reinterpret_cast<uint64_t>(state().nsMutableDictionaryClass));
        return core::Status::ok();
    }
    if (kind == ObjectKind::MapTable &&
        (selector == "strongToStrongObjectsMapTable" ||
         selector == "weakToStrongObjectsMapTable" ||
         selector == "strongToWeakObjectsMapTable" ||
         selector == "mapTableWithKeyOptions:valueOptions:")) {
        frame.generalPurpose[0] = createMapTable();
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSMapTable allocation failed");
    }
    if (kind == ObjectKind::Bundle && selector == "mainBundle") {
        frame.generalPurpose[0] = mainBundleObject();
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSBundle allocation failed");
    }
    if (kind == ObjectKind::Bundle &&
        (selector == "allFrameworks" || selector == "allBundles")) {
        std::vector<uint64_t> bundles;
        if (const uint64_t main = mainBundleObject(); main != 0) {
            bundles.push_back(main);
        }
        std::vector<uint64_t> existing;
        {
            std::lock_guard lock(state().mutex);
            for (const auto& [path, token] : state().bundlesByPath) {
                (void)path;
                if (token != 0) existing.push_back(token);
            }
        }
        for (const uint64_t token : existing) {
            if (std::find(bundles.begin(), bundles.end(), token) ==
                bundles.end()) {
                bundles.push_back(token);
            }
        }
        std::set<std::string> bundlePaths;
        for (const uint64_t classToken : objc::windowsRuntimeClasses()) {
            std::string imagePath;
            if (!objc::windowsClassImagePath(classToken, imagePath)) continue;
            const std::string bundlePath = bundlePathForImagePath(imagePath);
            if (bundlePath.find(".framework") != std::string::npos ||
                bundlePath.find(".bundle") != std::string::npos) {
                bundlePaths.insert(bundlePath);
            }
        }
        for (const auto& bundlePath : bundlePaths) {
            const uint64_t token = createBundleObject(bundlePath);
            if (token != 0) {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(token);
                    found != state().objects.end()) {
                    found->second.valid = true;
                }
            }
            if (token != 0 &&
                std::find(bundles.begin(), bundles.end(), token) ==
                    bundles.end()) {
                bundles.push_back(token);
            }
        }
        if (traceFoundationPlugin()) {
            std::fprintf(stderr, "[MosaicPlugin] %s count=%zu\n",
                         std::string(selector).c_str(), bundles.size());
            for (const uint64_t token : bundles) {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(token);
                    found != state().objects.end()) {
                    std::fprintf(stderr, "[MosaicPlugin]  bundle %s\n",
                                 found->second.text.c_str());
                }
            }
        }
        frame.generalPurpose[0] = createArray(std::move(bundles));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Bundle && selector == "bundleWithURL:") {
        frame.generalPurpose[0] =
            createBundleObject(foundationObjectPath(frame.generalPurpose[2]));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Bundle && selector == "bundleForClass:") {
        std::string imagePath;
        if (objc::windowsClassImagePath(frame.generalPurpose[2], imagePath)) {
            frame.generalPurpose[0] =
                createBundleObject(bundlePathForImagePath(imagePath));
            if (frame.generalPurpose[0] != 0) {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(
                        frame.generalPurpose[0]);
                    found != state().objects.end()) {
                    found->second.valid = true;
                }
            }
        } else {
            frame.generalPurpose[0] = mainBundleObject();
        }
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSBundle allocation failed");
    }
    if (kind == ObjectKind::Bundle && selector == "bundleWithIdentifier:") {
        std::string identifier;
        std::string mainIdentifier;
        {
            std::lock_guard lock(state().mutex);
            mainIdentifier = state().bundleIdentifier;
        }
        if (win32FoundationStringValue(frame, frame.generalPurpose[2],
                                       identifier) &&
            !identifier.empty() && identifier == mainIdentifier) {
            frame.generalPurpose[0] = mainBundleObject();
        } else {
            frame.generalPurpose[0] = 0;
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::Bundle && selector == "bundleWithPath:") {
        std::string path;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], path);
        frame.generalPurpose[0] = createBundleObject(std::move(path));
        return core::Status::ok();
    }
    if (kind == ObjectKind::URL &&
        (selector == "fileURLWithPath:" ||
         selector == "fileURLWithPath:isDirectory:" ||
         selector == "fileURLWithPath:isDirectory:relativeToURL:" ||
         selector == "fileURLWithFileSystemRepresentation:isDirectory:relativeToURL:" ||
         selector == "URLWithString:" ||
         selector == "URLWithString:relativeToURL:")) {
        std::string path;
        if (selector ==
            "fileURLWithFileSystemRepresentation:isDirectory:relativeToURL:") {
            const auto status = readGuestCString(
                frame, frame.generalPurpose[2], path,
                "NSURL file system representation");
            if (!status) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            path = resolveFoundationFileURLPath(
                std::move(path), frame.generalPurpose[4]);
        } else {
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], path);
            if (path.empty() && frame.generalPurpose[2] != 0) {
                (void)foundationTextForGuestStringObject(
                    frame, frame.generalPurpose[2], path);
            }
            if (path.empty() && traceFoundationPlugin() &&
                selector.find("fileURLWithPath:") == 0) {
                uint64_t guestIsa = 0;
                std::string clsName;
                (void)readGuestScalar(frame, frame.generalPurpose[2], guestIsa);
                if (guestIsa != 0) {
                    (void)objc::windowsRuntimeClassName(guestIsa, clsName);
                }
                std::fprintf(stderr, "[MosaicPlugin] URL %.*s path unreadable token=0x%llx isa=0x%llx class=%s\n",
                             static_cast<int>(selector.size()), selector.data(),
                             static_cast<unsigned long long>(frame.generalPurpose[2]),
                             static_cast<unsigned long long>(guestIsa),
                             clsName.c_str());
            }
            if (path.starts_with("file://")) path.erase(0, 7);
            if (selector == "fileURLWithPath:isDirectory:relativeToURL:") {
                path = resolveFoundationFileURLPath(
                    std::move(path), frame.generalPurpose[4]);
            }
        }
        if (traceFoundationPlugin() && !path.empty() && path.find("Info.plist") != std::string::npos) {
            std::fprintf(stderr, "[MosaicPlugin] fileURLWithPath Info.plist path='%s' selector=%.*s\n",
                         path.c_str(), static_cast<int>(selector.size()), selector.data());
        }
        frame.generalPurpose[0] = createURLObject(std::move(path));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Value && selector == "valueWithPointer:") {
        frame.generalPurpose[0] =
            createValueObject(frame.generalPurpose[2], "^v");
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSValue allocation failed");
    }
    if (kind == ObjectKind::Value &&
        (selector == "valueWithNonretainedObject:" ||
         selector == "valueWithUnretainedObject:")) {
        frame.generalPurpose[0] =
            createValueObject(frame.generalPurpose[2], "@");
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSValue allocation failed");
    }
    if (kind == ObjectKind::Value && selector == "valueWithBytes:objCType:") {
        std::string type;
        auto status = readGuestCString(
            frame, frame.generalPurpose[3], type,
            "NSValue valueWithBytes:objCType: type");
        if (!status) return status;
        const size_t size = foundationValueTypeSize(type);
        if (size == 0 || size > 64) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "NSValue valueWithBytes:objCType: unsupported type " + type);
        }
        const auto* bytes = readableGuestBytes(
            frame, frame.generalPurpose[2], size);
        if (bytes == nullptr) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "NSValue valueWithBytes:objCType: value is unmapped");
        }
        std::string data(reinterpret_cast<const char*>(bytes), size);
        frame.generalPurpose[0] =
            createValueObject(0, std::move(type), std::move(data));
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSValue allocation failed");
    }
    if (kind == ObjectKind::Value && selector == "valueWithRange:") {
        const uint64_t location = frame.generalPurpose[2];
        const uint64_t length = frame.generalPurpose[3];
        std::string data(sizeof(location) + sizeof(length), '\0');
        std::memcpy(data.data(), &location, sizeof(location));
        std::memcpy(data.data() + sizeof(location), &length, sizeof(length));
        frame.generalPurpose[0] = createValueObject(
            0, "{_NSRange=QQ}", std::move(data));
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSValue allocation failed");
    }
    if (kind == ObjectKind::RegularExpression &&
        selector == "regularExpressionWithPattern:options:error:") {
        std::string pattern;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2],
                                        pattern)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "NSRegularExpression pattern is invalid");
        }
        const uint64_t options = frame.generalPurpose[3];
        if (!compileFoundationRegex(pattern, options).has_value()) {
            frame.generalPurpose[0] = 0;
            if (frame.generalPurpose[4] != 0) {
                const uint64_t error = createErrorObject(
                    "NSRegularExpressionError", 2048);
                if (error != 0) {
                    auto* out = writableGuestBytes(
                        frame, frame.generalPurpose[4], sizeof(uint64_t));
                    if (out != nullptr) {
                        std::memcpy(out, &error, sizeof(error));
                    }
                }
            }
            return core::Status::ok();
        }
        frame.generalPurpose[0] =
            createRegularExpressionObject(std::move(pattern), options);
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSRegularExpression allocation failed");
    }
    if (kind == ObjectKind::Date) {
        constexpr double kReferenceDateUnix = 978307200.0;
        const auto readVector = [&frame]() {
            double value = 0.0;
            std::memcpy(&value, &frame.vectors[0][0], sizeof(value));
            return value;
        };
        if (selector == "date" || selector == "now") {
            frame.generalPurpose[0] = createDateObject(currentUnixTimeSeconds());
            return core::Status::ok();
        }
        if (selector == "dateWithTimeIntervalSinceNow:") {
            frame.generalPurpose[0] =
                createDateObject(currentUnixTimeSeconds() + readVector());
            return core::Status::ok();
        }
        if (selector == "dateWithTimeIntervalSince1970:") {
            frame.generalPurpose[0] = createDateObject(readVector());
            return core::Status::ok();
        }
        if (selector == "dateWithTimeIntervalSinceReferenceDate:") {
            frame.generalPurpose[0] =
                createDateObject(kReferenceDateUnix + readVector());
            return core::Status::ok();
        }
        if (selector == "distantPast") {
            frame.generalPurpose[0] = createDateObject(-62135769600.0);
            return core::Status::ok();
        }
        if (selector == "distantFuture") {
            frame.generalPurpose[0] = createDateObject(64092384000.0);
            return core::Status::ok();
        }
        if (selector == "timeIntervalSinceReferenceDate") {
            setLaneDouble(frame, 0,
                          currentUnixTimeSeconds() - kReferenceDateUnix);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Number) {
        if (selector == "numberWithBool:") {
            frame.generalPurpose[0] =
                createNumberObject(frame.generalPurpose[2] != 0 ? "1" : "0");
            return core::Status::ok();
        }
        if (selector == "numberWithInt:" || selector == "numberWithInteger:" ||
            selector == "numberWithLong:" || selector == "numberWithLongLong:" ||
            selector == "numberWithShort:" || selector == "numberWithChar:" ||
            selector == "numberWithUnsignedInteger:" ||
            selector == "numberWithUnsignedInt:" ||
            selector == "numberWithUnsignedLong:" ||
            selector == "numberWithUnsignedLongLong:") {
            frame.generalPurpose[0] = createNumberObject(
                std::to_string(static_cast<int64_t>(frame.generalPurpose[2])));
            return core::Status::ok();
        }
        if (selector == "numberWithDouble:" || selector == "numberWithFloat:") {
            double value = 0.0;
            std::memcpy(&value, &frame.vectors[0][0], sizeof(double));
            if (selector == "numberWithFloat:") {
                const float narrowed = static_cast<float>(value);
                value = narrowed;
            }
            frame.generalPurpose[0] = createNumberObject(std::to_string(value));
            return core::Status::ok();
        }
        if (selector == "decimalNumberWithDecimal:") {
            // Minimal NSDecimalNumber bridge: the decimal payload is not
            // decoded yet, but returning a valid number keeps callers alive.
            frame.generalPurpose[0] = createNumberObject("0");
            return core::Status::ok();
        }
        if (selector == "decimalNumberWithString:" ||
            selector == "decimalNumberWithString:locale:") {
            std::string text;
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], text);
            frame.generalPurpose[0] =
                createNumberObject(text.empty() ? "0" : std::move(text));
            return core::Status::ok();
        }
        if (selector == "zero" || selector == "one" ||
            selector == "notANumber") {
            frame.generalPurpose[0] = createNumberObject(
                selector == "zero" ? "0"
                : (selector == "one" ? "1" : "nan"));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::String && selector == "stringWithString:") {
        std::string text;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], text);
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    if (kind == ObjectKind::Error) {
        if (selector == "errorWithDomain:code:userInfo:") {
            std::string domain;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], domain);
            frame.generalPurpose[0] = createErrorObject(
                std::move(domain),
                static_cast<int64_t>(frame.generalPurpose[3]),
                frame.generalPurpose[4]);
            return core::Status::ok();
        }
        if (selector == "userInfoValueProviderForDomain:" ||
            selector == "setUserInfoValueProviderForDomain:provider:") {
            std::string domain;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], domain);
            std::lock_guard lock(state().mutex);
            if (selector == "setUserInfoValueProviderForDomain:provider:") {
                if (frame.generalPurpose[3] == 0) {
                    state().errorUserInfoProviders.erase(domain);
                } else {
                    state().errorUserInfoProviders.insert_or_assign(
                        std::move(domain), frame.generalPurpose[3]);
                }
                frame.generalPurpose[0] = 0;
            } else {
                const auto found = state().errorUserInfoProviders.find(domain);
                frame.generalPurpose[0] =
                    found == state().errorUserInfoProviders.end() ? 0 : found->second;
            }
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::OperationQueue &&
        (selector == "mainQueue" || selector == "currentQueue")) {
        frame.generalPurpose[0] = selector == "mainQueue"
            ? mainOperationQueueObject() : createOperationQueueObject();
        return core::Status::ok();
    }
    if (kind == ObjectKind::CharacterSet) {
        if (selector == "URLPathAllowedCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addAlphanumericRanges(payload);
                addCharacterString(payload, "-._~!$&'()*+,;=:@/");
            });
            return core::Status::ok();
        }
        if (selector == "URLQueryAllowedCharacterSet" ||
            selector == "URLFragmentAllowedCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addAlphanumericRanges(payload);
                addCharacterString(payload, "-._~!$&'()*+,;=:@/?");
            });
            return core::Status::ok();
        }
        if (selector == "URLHostAllowedCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addAlphanumericRanges(payload);
                addCharacterString(payload, "-._~!$&'()*+,;=[]");
            });
            return core::Status::ok();
        }
        if (selector == "URLUserAllowedCharacterSet" ||
            selector == "URLPasswordAllowedCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [&](ObjectPayload& payload) {
                addAlphanumericRanges(payload);
                addCharacterString(payload, "-._~!$&'()*+,;=");
                if (selector == "URLPasswordAllowedCharacterSet") {
                    addCharacterString(payload, ":");
                }
            });
            return core::Status::ok();
        }
        if (selector == "alphanumericCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addAlphanumericRanges(payload);
            });
            return core::Status::ok();
        }
        if (selector == "letterCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterRange(payload, 'A', 'Z');
                addCharacterRange(payload, 'a', 'z');
            });
            return core::Status::ok();
        }
        if (selector == "lowercaseLetterCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterRange(payload, 'a', 'z');
            });
            return core::Status::ok();
        }
        if (selector == "uppercaseLetterCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterRange(payload, 'A', 'Z');
            });
            return core::Status::ok();
        }
        if (selector == "decimalDigitCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterRange(payload, '0', '9');
            });
            return core::Status::ok();
        }
        if (selector == "whitespaceAndNewlineCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterRange(payload, 0x09, 0x0d);
                addCharacterRange(payload, 0x20, 0x20);
                addCharacterRange(payload, 0x85, 0x85);
                addCharacterRange(payload, 0xa0, 0xa0);
                addCharacterRange(payload, 0x1680, 0x1680);
                addCharacterRange(payload, 0x2000, 0x200a);
                addCharacterRange(payload, 0x2028, 0x2029);
                addCharacterRange(payload, 0x202f, 0x202f);
                addCharacterRange(payload, 0x205f, 0x205f);
                addCharacterRange(payload, 0x3000, 0x3000);
            });
            return core::Status::ok();
        }
        if (selector == "whitespaceCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterRange(payload, 0x09, 0x09);
                addCharacterRange(payload, 0x20, 0x20);
                addCharacterRange(payload, 0xa0, 0xa0);
                addCharacterRange(payload, 0x1680, 0x1680);
                addCharacterRange(payload, 0x2000, 0x200a);
                addCharacterRange(payload, 0x202f, 0x202f);
                addCharacterRange(payload, 0x205f, 0x205f);
                addCharacterRange(payload, 0x3000, 0x3000);
            });
            return core::Status::ok();
        }
        if (selector == "newlineCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterRange(payload, 0x0a, 0x0d);
                addCharacterRange(payload, 0x85, 0x85);
                addCharacterRange(payload, 0x2028, 0x2029);
            });
            return core::Status::ok();
        }
        if (selector == "punctuationCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterRange(payload, 0x21, 0x2f);
                addCharacterRange(payload, 0x3a, 0x40);
                addCharacterRange(payload, 0x5b, 0x60);
                addCharacterRange(payload, 0x7b, 0x7e);
            });
            return core::Status::ok();
        }
        if (selector == "symbolCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterString(payload, "$+<=>^`|~");
            });
            return core::Status::ok();
        }
        if (selector == "controlCharacterSet") {
            frame.generalPurpose[0] = cachedCharacterSet(selector, [](ObjectPayload& payload) {
                addCharacterRange(payload, 0x00, 0x1f);
                addCharacterRange(payload, 0x7f, 0x9f);
            });
            return core::Status::ok();
        }
        if (selector == "characterSetWithCharactersInString:") {
            std::string characters;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], characters);
            ObjectPayload payload;
            size_t offset = 0;
            while (offset < characters.size()) {
                const size_t start = offset;
                uint32_t codePoint = 0;
                (void)decodeUtf8CodePoint(characters, offset, codePoint);
                if (offset <= start) offset = start + 1;
                addCharacterRange(payload, codePoint, codePoint);
            }
            frame.generalPurpose[0] = createCharacterSetObject(std::move(payload));
            return core::Status::ok();
        }
        if (selector == "characterSetWithRange:") {
            const uint64_t location = frame.generalPurpose[2];
            const uint64_t length = frame.generalPurpose[3];
            ObjectPayload payload;
            if (length != 0 && location <= 0x10ffff &&
                length - 1 <= 0x10ffff - location) {
                addCharacterRange(payload, static_cast<uint32_t>(location),
                                  static_cast<uint32_t>(location + length - 1));
            }
            frame.generalPurpose[0] = createCharacterSetObject(std::move(payload));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Data) {
        auto readBytesArgument = [&](uint64_t address, uint64_t length) -> std::optional<std::string> {
            if (length > (1U << 24)) return std::nullopt;
            if (length == 0) return std::string();
            const auto* bytes = readableGuestBytes(
                frame, address, static_cast<size_t>(length));
            if (bytes == nullptr) return std::nullopt;
            return std::string(reinterpret_cast<const char*>(bytes),
                               static_cast<size_t>(length));
        };
        if (selector == "data" || selector == "dataWithCapacity:" ||
            selector == "dataWithLength:") {
            uint64_t length = 0;
            if (selector == "dataWithLength:") length = frame.generalPurpose[2];
            if (length > (1U << 24)) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = createDataObject(std::string(static_cast<size_t>(length), '\0'));
            return core::Status::ok();
        }
        if (selector == "dataWithBytes:length:" ||
            selector == "dataWithBytesNoCopy:length:" ||
            selector == "dataWithBytesNoCopy:length:freeWhenDone:") {
            auto bytes = readBytesArgument(frame.generalPurpose[2], frame.generalPurpose[3]);
            frame.generalPurpose[0] = bytes.has_value()
                ? createDataObject(std::move(*bytes)) : 0;
            const bool freeSource =
                selector == "dataWithBytesNoCopy:length:" ||
                (selector == "dataWithBytesNoCopy:length:freeWhenDone:" &&
                 frame.generalPurpose[4] != 0);
            if (freeSource) {
                releaseGuestNoCopyBuffer(frame.generalPurpose[2]);
            }
            return core::Status::ok();
        }
        if (selector == "dataWithData:") {
            std::string bytes;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(frame.generalPurpose[2]);
                    found != state().objects.end() &&
                    found->second.kind == ObjectKind::Data) {
                    bytes = found->second.text;
                }
            }
            frame.generalPurpose[0] = createDataObject(std::move(bytes));
            return core::Status::ok();
        }
        if (selector == "dataWithContentsOfFile:" ||
            selector == "dataWithContentsOfURL:" ||
            selector == "dataWithContentsOfFile:options:error:" ||
            selector == "dataWithContentsOfURL:options:error:") {
            const std::string path =
                foundationPathArgument(frame, frame.generalPurpose[2]);
            if (traceFoundationPlugin() && path.empty()) {
                uint64_t hostClass = 0;
                uint64_t guestIsa = 0;
                std::string clsName;
                const bool host = objc::windowsHostObjectClass(frame.generalPurpose[2], hostClass);
                if (host) {
                    (void)objc::windowsRuntimeClassName(hostClass, clsName);
                } else if (readGuestScalar(frame, frame.generalPurpose[2], guestIsa)) {
                    (void)objc::windowsRuntimeClassName(guestIsa, clsName);
                }
                std::fprintf(stderr, "[MosaicPlugin] dataWithContentsOf empty path selector=%.*s arg=0x%llx host=%d class=%s\n",
                             static_cast<int>(selector.size()), selector.data(),
                             static_cast<unsigned long long>(frame.generalPurpose[2]),
                             host ? 1 : 0, clsName.c_str());
            }
            const bool withError = selector.ends_with("options:error:");
            const uint64_t errorPointer =
                withError ? frame.generalPurpose[4] : 0;
            std::string bytes;
            const auto result = readFoundationFileData(path, bytes);
            if (traceFoundationPlugin() && (path.empty() || path.find("Info.plist") != std::string::npos)) {
                std::fprintf(stderr, "[MosaicPlugin] dataWithContentsOf '%s' result=%d bytes=%zu\n",
                             path.c_str(), static_cast<int>(result), bytes.size());
            }
            if (result != FoundationFileReadResult::Ok) {
                frame.generalPurpose[0] = 0;
                if (result == FoundationFileReadResult::TooLarge) {
                    clearFoundationGuestErrorPointer(frame, errorPointer);
                } else if (withError) {
                    const int64_t code =
                        result == FoundationFileReadResult::NotFound ? 260 : 256;
                    writeFoundationGuestErrorToken(frame, errorPointer, code);
                }
                return core::Status::ok();
            }
            const uint64_t data = createDataObject(std::move(bytes));
            if (data == 0) {
                frame.generalPurpose[0] = 0;
                if (withError) {
                    writeFoundationGuestErrorToken(
                        frame, errorPointer, 256);
                }
                return core::Status::ok();
            }
            clearFoundationGuestErrorPointer(frame, errorPointer);
            frame.generalPurpose[0] = data;
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::ProcessInfo && selector == "processInfo") {
        frame.generalPurpose[0] = processInfoObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSProcessInfo singleton allocation failed");
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::UserDefaults && selector == "standardUserDefaults") {
        frame.generalPurpose[0] = standardUserDefaultsObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSUserDefaults singleton allocation failed");
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::Thread &&
        (selector == "currentThread" || selector == "mainThread")) {
        frame.generalPurpose[0] = currentThreadObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSThread singleton allocation failed");
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::Thread &&
        (selector == "isMainThread" || selector == "isMultiThreaded")) {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (kind == ObjectKind::Thread &&
        selector == "detachNewThreadSelector:toTarget:withObject:") {
        const uint64_t threadSelector = frame.generalPurpose[2];
        const uint64_t target = frame.generalPurpose[3];
        const uint64_t object = frame.generalPurpose[4];
        frame.generalPurpose[0] = 0;
        if (target == 0 || threadSelector == 0) return core::Status::ok();
        std::array<uint64_t, 8> arguments{};
        arguments[0] = object;
        uint64_t ignored = 0;
        return invokeFoundationGuestSelector(
            frame, target, threadSelector, arguments, 1, ignored);
    }
    if (kind == ObjectKind::Thread &&
        selector == "detachNewThreadWithBlock:") {
        const uint64_t block = frame.generalPurpose[2];
        frame.generalPurpose[0] = 0;
        if (block == 0) return core::Status::ok();
        uint64_t ignored = 0;
        return invokeFoundationGuestBlock(frame, block, {}, 0, ignored);
    }
    if (selector == "sleepForTimeInterval:" &&
        (kind == ObjectKind::Thread || kind == ObjectKind::Generic)) {
        double interval = laneDouble(frame, 0);
        if (!(interval > 0.0)) interval = 0.0;
        interval = std::min(interval, 0.25);
        std::this_thread::sleep_for(
            std::chrono::duration<double>(interval));
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "sleepUntilDate:" &&
        (kind == ObjectKind::Thread || kind == ObjectKind::Generic)) {
        double targetSeconds = 0.0;
        {
            std::lock_guard lock(state().mutex);
            const auto found =
                state().objects.find(frame.generalPurpose[2]);
            if (found != state().objects.end() &&
                found->second.kind == ObjectKind::Date) {
                targetSeconds = found->second.scalarValue;
            }
        }
        double interval = targetSeconds - currentUnixTimeSeconds();
        if (!(interval > 0.0)) interval = 0.0;
        interval = std::min(interval, 0.25);
        std::this_thread::sleep_for(
            std::chrono::duration<double>(interval));
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (kind == ObjectKind::FileManager &&
        (selector == "defaultManager" || selector == "fileManager")) {
        frame.generalPurpose[0] = fileManagerObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSFileManager singleton allocation failed");
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::NotificationCenter &&
        selector == "defaultCenter") {
        frame.generalPurpose[0] = notificationCenterObjectForClass(classToken);
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSNotificationCenter singleton allocation failed");
        }
        return core::Status::ok();
    }
    if (kind == ObjectKind::Notification) {
        if (selector == "notificationWithName:object:" ||
            selector == "notificationWithName:object:userInfo:") {
            std::string name;
            if (frame.generalPurpose[2] != 0) {
                (void)win32FoundationStringValue(
                    frame, frame.generalPurpose[2], name);
            }
            const uint64_t userInfo =
                selector == "notificationWithName:object:userInfo:"
                    ? frame.generalPurpose[4] : 0;
            frame.generalPurpose[0] = createNotificationObject(
                std::move(name), frame.generalPurpose[3], userInfo);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::RunLoop &&
        (selector == "currentRunLoop" || selector == "mainRunLoop")) {
        frame.generalPurpose[0] =
            runLoopObject(selector == "mainRunLoop");
        return core::Status::ok();
    }
    if (kind == ObjectKind::Timer) {
        const double interval = laneDouble(frame, 0);
        if (selector ==
                "scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:" ||
            selector ==
                "timerWithTimeInterval:target:selector:userInfo:repeats:") {
            frame.generalPurpose[0] = createTimerObject(
                interval, frame.generalPurpose[5] != 0,
                frame.generalPurpose[2], frame.generalPurpose[3],
                frame.generalPurpose[4], 0);
            return core::Status::ok();
        }
        if (selector == "scheduledTimerWithTimeInterval:repeats:block:" ||
            selector == "timerWithTimeInterval:repeats:block:") {
            frame.generalPurpose[0] = createTimerObject(
                interval, frame.generalPurpose[2] != 0, 0, 0, 0,
                frame.generalPurpose[3]);
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Locale) {
        if (selector == "currentLocale" ||
            selector == "autoupdatingCurrentLocale" ||
            selector == "systemLocale") {
            frame.generalPurpose[0] = currentLocaleSingleton();
            return core::Status::ok();
        }
        if (selector == "localeWithLocaleIdentifier:") {
            std::string identifier;
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], identifier);
            frame.generalPurpose[0] =
                createLocaleObject(std::move(identifier));
            return core::Status::ok();
        }
        if (selector == "preferredLanguages") {
            const uint64_t language = createString("en-US");
            frame.generalPurpose[0] =
                language != 0 ? createArray({language}) : 0;
            return core::Status::ok();
        }
        if (selector == "componentsFromLocaleIdentifier:") {
            std::string identifier;
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], identifier);
            identifier = normalizeLocaleIdentifier(std::move(identifier));
            std::string language;
            std::string script;
            std::string region;
            std::string variant;
            size_t start = 0;
            size_t componentIndex = 0;
            while (start <= identifier.size()) {
                const size_t separator = identifier.find('_', start);
                const size_t end = separator == std::string::npos
                    ? identifier.size() : separator;
                const std::string component =
                    identifier.substr(start, end - start);
                if (!component.empty()) {
                    if (componentIndex == 0) language = component;
                    else if (component.size() == 4 && script.empty())
                        script = component;
                    else if (component.size() == 2 && region.empty())
                        region = component;
                    else if (variant.empty()) variant = component;
                    ++componentIndex;
                }
                if (separator == std::string::npos) break;
                start = separator + 1;
            }
            std::unordered_map<std::string, uint64_t> values;
            const auto addComponent = [&](std::string_view key,
                                          std::string_view alias,
                                          const std::string& value) {
                if (value.empty()) return;
                const uint64_t token = createString(std::string(value));
                if (token == 0) return;
                values.emplace(std::string(key), token);
                values.emplace(std::string(alias), token);
            };
            addComponent("NSLocaleLanguageCode", "kCFLocaleLanguageCodeKey",
                         language);
            addComponent("NSLocaleScriptCode", "kCFLocaleScriptCodeKey",
                         script);
            addComponent("NSLocaleCountryCode", "kCFLocaleCountryCodeKey",
                         region);
            addComponent("NSLocaleVariantCode", "kCFLocaleVariantCodeKey",
                         variant);
            frame.generalPurpose[0] = createDictionary(std::move(values));
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Null && selector == "null") {
        frame.generalPurpose[0] = nullObject();
        return core::Status::ok();
    }
    if (kind == ObjectKind::ValueTransformer) {
        if (selector == "setValueTransformer:forName:") {
            std::string name;
            if (defaultsKey(frame, frame.generalPurpose[3], name)) {
                std::lock_guard lock(state().mutex);
                if (frame.generalPurpose[2] == 0) {
                    state().valueTransformers.erase(name);
                } else {
                    state().valueTransformers.insert_or_assign(
                        std::move(name), frame.generalPurpose[2]);
                }
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "valueTransformerForName:") {
            std::string name;
            if (!defaultsKey(frame, frame.generalPurpose[2], name)) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            std::lock_guard lock(state().mutex);
            const auto found = state().valueTransformers.find(name);
            frame.generalPurpose[0] =
                found == state().valueTransformers.end() ? 0 : found->second;
            return core::Status::ok();
        }
        if (selector == "valueTransformerNames") {
            std::vector<std::string> names;
            {
                std::lock_guard lock(state().mutex);
                names.reserve(state().valueTransformers.size());
                for (const auto& [name, token] : state().valueTransformers) {
                    (void)token;
                    names.push_back(name);
                }
            }
            std::sort(names.begin(), names.end());
            std::vector<uint64_t> tokens;
            tokens.reserve(names.size());
            for (const auto& name : names) {
                const uint64_t token = createString(name);
                if (token != 0) tokens.push_back(token);
            }
            frame.generalPurpose[0] = createArray(std::move(tokens));
            return core::Status::ok();
        }
        if (selector == "transformedValueClass" ||
            selector == "reverseTransformedValueClass" ||
            selector == "allowsReverseTransformation") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
    }
    if (kind == ObjectKind::Value &&
        (selector == "valueWithPoint:" || selector == "valueWithCGPoint:" ||
         selector == "valueWithSize:" || selector == "valueWithCGSize:" ||
         selector == "valueWithRect:" || selector == "valueWithCGRect:")) {
        std::string type;
        std::string data;
        if (selector == "valueWithPoint:" || selector == "valueWithCGPoint:" ||
            selector == "valueWithSize:" || selector == "valueWithCGSize:") {
            const double first = laneDouble(frame, 0);
            const double second = laneDouble(frame, 1);
            type = selector.find("Size") != std::string::npos
                ? "{CGSize=dd}" : "{CGPoint=dd}";
            data.resize(16, '\0');
            std::memcpy(data.data(), &first, sizeof(first));
            std::memcpy(data.data() + 8, &second, sizeof(second));
        } else {
            const double x = laneDouble(frame, 0);
            const double y = laneDouble(frame, 1);
            const double width = laneDouble(frame, 2);
            const double height = laneDouble(frame, 3);
            type = "{CGRect={CGPoint=dd}{CGSize=dd}}";
            data.resize(32, '\0');
            std::memcpy(data.data(), &x, sizeof(x));
            std::memcpy(data.data() + 8, &y, sizeof(y));
            std::memcpy(data.data() + 16, &width, sizeof(width));
            std::memcpy(data.data() + 24, &height, sizeof(height));
        }
        frame.generalPurpose[0] =
            createValueObject(0, std::move(type), std::move(data));
        return frame.generalPurpose[0] != 0
            ? core::Status::ok()
            : core::Status::error(core::StatusCode::InternalError,
                                  "NSValue allocation failed");
    }
    if (kind == ObjectKind::RegularExpression &&
        selector == "escapedPatternForString:") {
        std::string input;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], input);
        std::string escaped;
        escaped.reserve(input.size() * 2);
        for (const char ch : input) {
            if (std::strchr(".^$*+?()[]{}|\\", ch) != nullptr) {
                escaped.push_back('\\');
            }
            escaped.push_back(ch);
        }
        frame.generalPurpose[0] = createString(std::move(escaped));
        return core::Status::ok();
    }
    if (kind == ObjectKind::FileManager &&
        selector == "temporaryDirectory") {
        frame.generalPurpose[0] = createURLObject("/tmp");
        return core::Status::ok();
    }
    if (kind == ObjectKind::FileHandle &&
        (selector == "fileHandleForReadingAtPath:" ||
         selector == "fileHandleForWritingAtPath:" ||
         selector == "fileHandleForUpdatingAtPath:")) {
        std::string path =
            foundationPathArgument(frame, frame.generalPurpose[2]);
        std::error_code error;
        const std::filesystem::path hostPath(
            hostPathForFoundationPath(path));
        const bool exists = !path.empty() &&
            std::filesystem::exists(hostPath, error) && !error &&
            !std::filesystem::is_directory(hostPath, error);
        if (!exists) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createFileHandleObject(
            std::move(path), selector != "fileHandleForReadingAtPath:");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

struct FoundationTextStyle {
    double fontSize = 13.0;
    int fontWeight = 400;
    std::string fontFamily;
    double color[4] = {0.0, 0.0, 0.0, 1.0};
};

uint64_t foundationDictionaryTokenValue(uint64_t dictionaryToken,
                                        std::string_view key) {
    if (dictionaryToken == 0) return 0;
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(dictionaryToken);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Dictionary) {
        return 0;
    }
    const auto value = found->second.keyedValues.find(std::string(key));
    return value == found->second.keyedValues.end() ? 0 : value->second;
}

FoundationTextStyle foundationTextStyleFromAttributes(uint64_t attributes) {
    FoundationTextStyle style;
    if (attributes == 0) return style;
    if (const uint64_t fontToken =
            foundationDictionaryTokenValue(attributes, "NSFont");
        fontToken != 0) {
        double fontSize = style.fontSize;
        int fontWeight = style.fontWeight;
        std::string family;
        if (appkit::appKitFontMetrics(fontToken, fontSize, fontWeight, family)) {
            style.fontSize = fontSize;
            style.fontWeight = fontWeight;
            style.fontFamily = std::move(family);
        }
    }
    if (const uint64_t colorToken =
            foundationDictionaryTokenValue(attributes, "NSColor");
        colorToken != 0) {
        double components[4] = {};
        if (appkit::appKitColorComponents(colorToken, components)) {
            for (size_t index = 0; index < 4; ++index) {
                style.color[index] = components[index];
            }
        }
    }
    return style;
}

core::Status dispatchStringMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    const ObjectPayload& object,
    std::string_view selector,
    bool& handled) {
    handled = true;
    const uint64_t receiver = frame.generalPurpose[0];
    const auto laneDoubleValue = [&](size_t index) {
        double value = 0.0;
        std::memcpy(&value, &frame.vectors[index][0], sizeof(value));
        return value;
    };
    if (selector == "drawAtPoint:withAttributes:" ||
        selector == "drawInRect:withAttributes:" ||
        selector == "drawWithRect:options:attributes:context:" ||
        selector == "drawAtPoint:" || selector == "drawInRect:") {
        double x = laneDoubleValue(0);
        double y = laneDoubleValue(1);
        uint64_t attributes = 0;
        if (selector == "drawAtPoint:withAttributes:" ||
            selector == "drawInRect:withAttributes:") {
            attributes = frame.generalPurpose[2];
        } else if (selector == "drawWithRect:options:attributes:context:") {
            attributes = frame.generalPurpose[3];
        }
        const FoundationTextStyle style =
            foundationTextStyleFromAttributes(attributes);
        if (const auto context = appkit::currentSceneGraphicsContext();
            context != 0 && appkit::sceneGraphicsContextExists(context) &&
            !object.text.empty()) {
            appkit::drawSceneGraphicsText(
                context, object.text, x, y, style.fontSize, style.color[0],
                style.color[1], style.color[2], style.color[3],
                style.fontFamily, style.fontWeight);
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "sizeWithAttributes:") {
        const FoundationTextStyle style =
            foundationTextStyleFromAttributes(frame.generalPurpose[2]);
        const double width = static_cast<double>(
            graphics::SoftwareSceneRenderer::measureTextWidth(object.text,
                                                              style.fontSize));
        const double height = static_cast<double>(
            graphics::SoftwareSceneRenderer::textLineHeight(style.fontSize));
        for (size_t index = 0; index < 2; ++index) {
            frame.vectors[index][1] = 0;
        }
        std::memcpy(&frame.vectors[0][0], &width, sizeof(width));
        std::memcpy(&frame.vectors[1][0], &height, sizeof(height));
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "boundingRectWithSize:options:attributes:context:") {
        const FoundationTextStyle style =
            foundationTextStyleFromAttributes(frame.generalPurpose[3]);
        double width = static_cast<double>(
            graphics::SoftwareSceneRenderer::measureTextWidth(object.text,
                                                              style.fontSize));
        const double maxWidth = laneDoubleValue(2);
        if (maxWidth > 0.0 && width > maxWidth) width = maxWidth;
        const double height = static_cast<double>(
            graphics::SoftwareSceneRenderer::textLineHeight(style.fontSize));
        const double values[4] = {0.0, 0.0, width, height};
        for (size_t index = 0; index < 4; ++index) {
            frame.vectors[index][1] = 0;
            std::memcpy(&frame.vectors[index][0], &values[index],
                        sizeof(double));
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "init" || selector == "description") {
        frame.generalPurpose[0] = frame.generalPurpose[0];
        return core::Status::ok();
    }
    if (selector == "initWithBytesNoCopy:length:encoding:freeWhenDone:" ||
        selector == "initWithBytes:length:encoding:" ||
        selector == "initWithBytes:length:" ||
        selector == "initWithBytesNoCopy:length:") {
        const uint64_t bytesAddress = frame.generalPurpose[2];
        const uint64_t length = frame.generalPurpose[3];
        uint64_t encoding = 4U;
        if (selector == "initWithBytesNoCopy:length:encoding:freeWhenDone:" ||
            selector == "initWithBytes:length:encoding:") {
            encoding = frame.generalPurpose[4];
        }
        if (length > (1U << 24) || (encoding != 1U && encoding != 4U && encoding != 5U)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (length == 0) {
            frame.generalPurpose[0] = createString({});
            return core::Status::ok();
        }
        const auto* bytes = readableGuestBytes(
            frame, bytesAddress, static_cast<size_t>(length));
        if (bytes == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createString(std::string(
            reinterpret_cast<const char*>(bytes), static_cast<size_t>(length)));
        return core::Status::ok();
    }
    if (selector == "initWithCharacters:length:" ||
        selector == "initWithCharactersNoCopy:length:freeWhenDone:") {
        const uint64_t address = frame.generalPurpose[2];
        const uint64_t length = frame.generalPurpose[3];
        if (length > (1U << 24)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (length == 0) {
            frame.generalPurpose[0] = createString({});
            return core::Status::ok();
        }
        const auto* bytes = readableGuestBytes(
            frame, address, static_cast<size_t>(length * 2U));
        if (bytes == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createString(
            utf16LeToUtf8(bytes, static_cast<size_t>(length)));
        return core::Status::ok();
    }
    if (selector == "characterAtIndex:") {
        const auto utf16 = utf8ToUtf16Le(object.text);
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        frame.generalPurpose[0] =
            index < utf16.size() ? static_cast<uint64_t>(utf16[index]) : 0;
        return core::Status::ok();
    }
    if (selector == "getCharacters:") {
        const uint64_t address = frame.generalPurpose[2];
        const auto utf16 = utf8ToUtf16Le(object.text);
        if (!utf16.empty()) {
            auto* out = writableGuestBytes(frame, address, utf16.size() * 2U);
            if (out == nullptr) {
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "NSString getCharacters: destination is not writable");
            }
            for (size_t index = 0; index < utf16.size(); ++index) {
                out[index * 2] = static_cast<uint8_t>(utf16[index] & 0xff);
                out[index * 2 + 1] = static_cast<uint8_t>(utf16[index] >> 8);
            }
        }
        return core::Status::ok();
    }
    if (selector == "getCharacters:range:") {
        const uint64_t address = frame.generalPurpose[2];
        const uint64_t location = frame.generalPurpose[3];
        const uint64_t requested = frame.generalPurpose[4];
        const auto utf16 = utf8ToUtf16Le(object.text);
        if (location <= utf16.size()) {
            const size_t count = static_cast<size_t>(std::min<uint64_t>(
                requested, utf16.size() - location));
            if (count != 0) {
                auto* out = writableGuestBytes(frame, address, count * 2U);
                if (out == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "NSString getCharacters:range: destination is not writable");
                }
                for (size_t index = 0; index < count; ++index) {
                    const uint16_t unit = utf16[static_cast<size_t>(location) + index];
                    out[index * 2] = static_cast<uint8_t>(unit & 0xff);
                    out[index * 2 + 1] = static_cast<uint8_t>(unit >> 8);
                }
            }
        }
        return core::Status::ok();
    }
    if (selector == "initWithUTF8String:" ||
        selector == "initWithCString:encoding:" ||
        selector == "initWithCString:") {
        std::string text;
        if (frame.generalPurpose[2] == 0) {
            frame.generalPurpose[0] = createString({});
            return core::Status::ok();
        }
        auto status = readGuestCString(frame, frame.generalPurpose[2], text,
                                       "NSString UTF-8 input");
        if (!status) return status;
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    if (selector == "UTF8String" || selector == "fileSystemRepresentation") {
        frame.generalPurpose[0] = object.utf8Address;
        return core::Status::ok();
    }
    if (selector == "getFileSystemRepresentation:maxLength:") {
        const uint64_t buffer = frame.generalPurpose[2];
        const uint64_t capacity = frame.generalPurpose[3];
        if (buffer == 0 || capacity == 0 ||
            object.text.size() + 1U > capacity) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        auto* out = writableGuestBytes(
            frame, buffer, static_cast<size_t>(capacity));
        if (out == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::memcpy(out, object.text.c_str(), object.text.size() + 1U);
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "_fastCStringContents:") {
        uint64_t result = object.utf8Address;
        if (result != 0 && frame.generalPurpose[2] != 0) {
            const auto* terminator = readableGuestBytes(
                frame, result + object.text.size(), 1);
            if (terminator == nullptr || *terminator != 0) result = 0;
        }
        frame.generalPurpose[0] = result;
        return core::Status::ok();
    }
    if (selector == "cStringUsingEncoding:") {
        const uint64_t encoding = frame.generalPurpose[2];
        // NSASCIIStringEncoding (1), NSUTF8StringEncoding (4), and the
        // default C-string encodings share the UTF-8 arena representation.
        frame.generalPurpose[0] =
            (encoding == 1 || encoding == 4) ? object.utf8Address : 0;
        return core::Status::ok();
    }
    if (selector == "getFileSystemRepresentation:maxLength:") {
        const uint64_t destination = frame.generalPurpose[2];
        const size_t capacity = static_cast<size_t>(frame.generalPurpose[3]);
        if (destination == 0 || capacity <= object.text.size() ||
            capacity > (1U << 20)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        auto* out = writableGuestBytes(frame, destination, capacity);
        if (out == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (!object.text.empty()) {
            std::memcpy(out, object.text.data(), object.text.size());
        }
        out[object.text.size()] = 0;
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "getCString:maxLength:encoding:") {
        const uint64_t destination = frame.generalPurpose[2];
        const size_t capacity = static_cast<size_t>(frame.generalPurpose[3]);
        const uint64_t encoding = frame.generalPurpose[4];
        if ((encoding != 1 && encoding != 4) || capacity <= object.text.size() ||
            capacity > (1U << 20)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        auto* out = writableGuestBytes(frame, destination, capacity);
        if (out == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (!object.text.empty()) {
            std::memcpy(out, object.text.data(), object.text.size());
        }
        out[object.text.size()] = 0;
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "length") {
        frame.generalPurpose[0] =
            utf16OffsetForUtf8ByteOffset(object.text, object.text.size());
        return core::Status::ok();
    }
    if (selector == "lengthOfBytesUsingEncoding:" ||
        selector == "maximumLengthOfBytesUsingEncoding:") {
        const uint64_t encoding = frame.generalPurpose[2];
        if (encoding == 10U || encoding == 0x90000100U ||
            encoding == 0x94000100U) {
            frame.generalPurpose[0] = utf8ToUtf16Le(object.text).size() * 2U;
        } else {
            frame.generalPurpose[0] = object.text.size();
        }
        return core::Status::ok();
    }
    if (selector == "canBeConvertedToEncoding:") {
        const uint64_t encoding = frame.generalPurpose[2];
        frame.generalPurpose[0] =
            (encoding == 1U || encoding == 4U || encoding == 5U ||
             encoding == 10U || encoding == 0x90000100U ||
             encoding == 0x94000100U)
                ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "initWithFormat:arguments:") {
        std::string format;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], format);
        frame.generalPurpose[0] = createString(formatStringWithGuestArgumentList(
            frame, format, frame.generalPurpose[3]));
        return core::Status::ok();
    }
    if (selector == "initWithFormat:" || selector == "initWithString:") {
        if (selector == "initWithString:") {
            std::string text;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], text);
            frame.generalPurpose[0] = createString(std::move(text));
            return core::Status::ok();
        }
        std::string format;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], format);
        frame.generalPurpose[0] = createString(formatStringWithGuestStackArguments(
            frame, format, frame.stackPointer));
        return core::Status::ok();
    }
    if (selector == "boolValue") {
        const bool truthy = object.text == "YES" || object.text == "true" ||
                            object.text == "TRUE" ||
                            std::strtoll(object.text.c_str(), nullptr, 10) != 0;
        frame.generalPurpose[0] = truthy ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "integerValue" || selector == "intValue" ||
        selector == "longLongValue") {
        frame.generalPurpose[0] = static_cast<uint64_t>(
            std::strtoll(object.text.c_str(), nullptr, 10));
        return core::Status::ok();
    }
    if (selector == "isEqualToString:" || selector == "isEqual:") {
        std::string other;
        const bool readable = win32FoundationStringValue(
            frame, frame.generalPurpose[2], other);
        frame.generalPurpose[0] =
            readable && other == object.text ? 1U : 0U;
        if (traceFoundationPlugin() && !readable) {
            std::fprintf(stderr, "[MosaicPlugin] string isEqual unreadable other=0x%llx self=%s\n",
                         static_cast<unsigned long long>(frame.generalPurpose[2]),
                         object.text.c_str());
        }
        return core::Status::ok();
    }
    if (selector == "compare:" || selector == "caseInsensitiveCompare:" ||
        selector == "localizedCompare:" ||
        selector == "localizedCaseInsensitiveCompare:" ||
        selector == "localizedStandardCompare:" ||
        selector == "compare:options:" || selector == "compare:options:range:" ||
        selector == "compare:options:range:locale:") {
        std::string other;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], other);
        const bool ranged = selector == "compare:options:range:" ||
                            selector == "compare:options:range:locale:";
        bool caseInsensitive =
            selector == "caseInsensitiveCompare:" ||
            selector == "localizedCaseInsensitiveCompare:" ||
            selector == "localizedStandardCompare:";
        if (selector == "compare:options:" || ranged) {
            caseInsensitive = (frame.generalPurpose[3] & 1U) != 0;
        }
        std::string left = object.text;
        std::string right = other;
        if (ranged) {
            const size_t location = static_cast<size_t>(frame.generalPurpose[4]);
            const size_t length = static_cast<size_t>(frame.generalPurpose[5]);
            size_t startByte = 0;
            size_t endByte = 0;
            if (foundationRegexRangeBytes(
                    object.text, location, length, startByte, endByte)) {
                left = object.text.substr(startByte, endByte - startByte);
            } else {
                left.clear();
            }
        }
        if (caseInsensitive) {
            std::transform(left.begin(), left.end(), left.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            std::transform(right.begin(), right.end(), right.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        }
        const int result = left.compare(right);
        frame.generalPurpose[0] = static_cast<uint64_t>(
            static_cast<int64_t>(result < 0 ? -1 : (result > 0 ? 1 : 0)));
        return core::Status::ok();
    }
    if (selector == "appendString:" || selector == "appendFormat:") {
        std::string addition;
        if (selector == "appendString:") {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], addition);
        } else {
            std::string format;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], format);
            addition = formatStringWithGuestStackArguments(
                frame, format, frame.stackPointer);
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::String) {
            found->second.text += addition;
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "setString:") {
        std::string replacement;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], replacement);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::String) {
            found->second.text = std::move(replacement);
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "insertString:atIndex:") {
        std::string addition;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], addition);
        bool exact = false;
        const size_t index = std::min(
            utf8ByteOffsetForUtf16Offset(
                object.text, static_cast<size_t>(frame.generalPurpose[3]), exact),
            object.text.size());
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::String) {
            auto& text = found->second.text;
            text.insert(std::min(index, text.size()), addition);
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "deleteCharactersInRange:") {
        const size_t location = static_cast<size_t>(frame.generalPurpose[2]);
        const size_t length = static_cast<size_t>(frame.generalPurpose[3]);
        size_t startByte = 0;
        size_t endByte = 0;
        const bool valid = foundationRegexRangeBytes(
            object.text, location, length, startByte, endByte);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::String && valid) {
            auto& text = found->second.text;
            if (startByte <= text.size()) {
                const size_t end = std::min(endByte, text.size());
                if (startByte < end) text.erase(startByte, end - startByte);
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "replaceCharactersInRange:withString:") {
        const size_t location = static_cast<size_t>(frame.generalPurpose[2]);
        const size_t length = static_cast<size_t>(frame.generalPurpose[3]);
        std::string replacement;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[4], replacement);
        size_t startByte = 0;
        size_t endByte = 0;
        const bool valid = foundationRegexRangeBytes(
            object.text, location, length, startByte, endByte);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::String && valid) {
            auto& text = found->second.text;
            if (startByte <= text.size()) {
                text.replace(startByte,
                             std::min(endByte, text.size()) - startByte,
                             replacement);
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "hash") {
        frame.generalPurpose[0] = std::hash<std::string>{}(object.text);
        return core::Status::ok();
    }
    if (selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = frame.generalPurpose[0];
        return core::Status::ok();
    }
    if (selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "propertyList" ||
        selector == "propertyListFromStringsFileFormat") {
        core::PropertyListValue parsed;
        std::int64_t format = 0;
        if (!parseFoundationPropertyListData(object.text, parsed, format)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createFoundationObjectFromPlist(parsed);
        return core::Status::ok();
    }
    if (selector == "dataUsingEncoding:" ||
        selector == "dataUsingEncoding:allowLossyConversion:") {
        const uint64_t encoding = frame.generalPurpose[2];
        if (encoding == 1U || encoding == 4U || encoding == 5U) {
            frame.generalPurpose[0] = createDataObject(object.text);
        } else {
            frame.generalPurpose[0] = 0;
        }
        return core::Status::ok();
    }
    if (selector == "initWithData:encoding:" ||
        selector == "initWithData:") {
        std::string bytes;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Data) {
                bytes = found->second.text;
            }
        }
        const uint64_t encoding = selector == "initWithData:encoding:"
            ? frame.generalPurpose[3] : 4U;
        if (encoding != 1U && encoding != 4U && encoding != 5U) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createString(std::move(bytes));
        return core::Status::ok();
    }
    if (selector == "stringByAddingPercentEncodingWithAllowedCharacters:") {
        ObjectPayload set;
        bool foundSet = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::CharacterSet) {
                set = found->second;
                foundSet = true;
            }
        }
        if (!foundSet) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createString(
            percentEncodeString(object.text, set));
        return core::Status::ok();
    }
    if (selector == "stringByRemovingPercentEncoding") {
        const auto decoded = percentDecodeString(object.text);
        frame.generalPurpose[0] = decoded.has_value()
            ? createString(*decoded) : 0;
        return core::Status::ok();
    }
    if (selector == "stringByAddingPercentEscapesUsingEncoding:") {
        ObjectPayload legacy;
        legacy.kind = ObjectKind::CharacterSet;
        addAlphanumericRanges(legacy);
        addCharacterString(legacy, "-._~");
        frame.generalPurpose[0] = createString(
            percentEncodeString(object.text, legacy));
        return core::Status::ok();
    }
    if (selector == "stringByTrimmingCharactersInSet:") {
        ObjectPayload set;
        bool foundSet = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::CharacterSet) {
                set = found->second;
                foundSet = true;
            }
        }
        if (!foundSet) {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        auto isTrimmed = [&](unsigned char byte) {
            return characterSetContains(set, byte);
        };
        size_t start = 0;
        size_t end = object.text.size();
        while (start < end && isTrimmed(static_cast<unsigned char>(object.text[start]))) {
            ++start;
        }
        while (end > start && isTrimmed(static_cast<unsigned char>(object.text[end - 1]))) {
            --end;
        }
        frame.generalPurpose[0] = createString(object.text.substr(start, end - start));
        return core::Status::ok();
    }
    if (selector == "componentsSeparatedByCharactersInSet:") {
        ObjectPayload set;
        bool foundSet = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::CharacterSet) {
                set = found->second;
                foundSet = true;
            }
        }
        std::vector<uint64_t> components;
        if (!foundSet) {
            components.push_back(createString(object.text));
        } else {
            size_t start = 0;
            for (size_t index = 0; index <= object.text.size(); ++index) {
                const bool end = index == object.text.size();
                if (!end && !characterSetContains(
                        set, static_cast<unsigned char>(object.text[index]))) {
                    continue;
                }
                components.push_back(createString(object.text.substr(start, index - start)));
                start = index + 1;
            }
        }
        frame.generalPurpose[0] = createArray(std::move(components));
        return core::Status::ok();
    }
    auto argumentString = [&](size_t index, std::string& out) {
        return win32FoundationStringValue(frame, frame.generalPurpose[index], out);
    };
    if (selector == "packedPaths_packedPathEntryReturningRepresentedUnicharRange:" ||
        selector == "packedPaths_packedPathEntryReturningRepresentedFileURLRange:" ||
        selector == "packedPaths_testing_packedPathEntry" ||
        selector == "packedPaths_testing_supportsReuseWhenAppending" ||
        selector == "packedPaths_testing_supportsOptimizedPathTransformations") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "packedPaths_stringWithoutPathEntryBacking") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "packedPaths_testing_stringBySharingStorageWithDerivedString:") {
        std::string other;
        if (!argumentString(2, other)) other = object.text;
        frame.generalPurpose[0] = createString(std::move(other));
        return core::Status::ok();
    }
    if (selector == "stringByAppendingString:") {
        std::string other;
        (void)argumentString(2, other);
        frame.generalPurpose[0] = createString(object.text + other);
        return core::Status::ok();
    }
    if (selector == "stringByAppendingPathComponent:" ||
        selector == "stringByAppendingPathExtension:") {
        std::string other;
        (void)argumentString(2, other);
        std::string result = object.text;
        if (selector == "stringByAppendingPathComponent:") {
            if (!result.empty() && result.back() != '/' &&
                result.back() != '\\' && !other.empty()) {
                result += '/';
            }
            result += other;
        } else if (!other.empty()) {
            if (!result.empty() && result.back() != '.') result += '.';
            result += other;
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "lastPathComponent" || selector == "pathExtension" ||
        selector == "stringByDeletingLastPathComponent" ||
        selector == "stringByDeletingPathExtension") {
        std::string result;
        const size_t slash = object.text.find_last_of("/\\");
        const size_t nameStart = slash == std::string::npos ? 0 : slash + 1;
        if (selector == "lastPathComponent") {
            result = object.text.substr(nameStart);
        } else if (selector == "stringByDeletingLastPathComponent") {
            if (slash == std::string::npos) {
                result.clear();
            } else if (slash == 0) {
                result = "/";
            } else if (slash == 2 && object.text.size() >= 2 &&
                       object.text[1] == ':') {
                result = object.text.substr(0, 3);
            } else {
                result = object.text.substr(0, slash);
            }
        } else {
            const size_t dot = object.text.find_last_of('.');
            if (dot != std::string::npos && dot >= nameStart) {
                result = selector == "pathExtension"
                    ? object.text.substr(dot + 1)
                    : object.text.substr(0, dot);
            } else if (selector == "pathExtension") {
                result.clear();
            } else {
                result = object.text;
            }
        }
        if (traceFoundationPlugin() && selector == "pathExtension") {
            std::fprintf(stderr, "[MosaicPlugin] pathExtension %s -> %s\n",
                         object.text.c_str(), result.c_str());
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "stringByExpandingTildeInPath") {
        std::string result = object.text;
        if (!result.empty() && result.front() == '~' &&
            (result.size() == 1 || result[1] == '/')) {
            result = guestHome() + result.substr(1);
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "stringByStandardizingPath" ||
        selector == "stringByResolvingSymlinksInPath") {
        frame.generalPurpose[0] =
            createString(normalizeFoundationPath(object.text));
        return core::Status::ok();
    }
    if (selector == "isAbsolutePath") {
        const bool absolute = !object.text.empty() &&
            (object.text.front() == '/' ||
             (object.text.size() >= 3 &&
              ((object.text[0] >= 'A' && object.text[0] <= 'Z') ||
               (object.text[0] >= 'a' && object.text[0] <= 'z')) &&
              object.text[1] == ':' &&
              (object.text[2] == '/' || object.text[2] == '\\')));
        frame.generalPurpose[0] = absolute ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "hasPrefix:" || selector == "hasSuffix:" ||
        selector == "containsString:") {
        std::string other;
        (void)argumentString(2, other);
        bool match = false;
        if (selector == "hasPrefix:") {
            match = object.text.size() >= other.size() &&
                    object.text.compare(0, other.size(), other) == 0;
        } else if (selector == "hasSuffix:") {
            match = object.text.size() >= other.size() &&
                    object.text.compare(object.text.size() - other.size(),
                                        other.size(), other) == 0;
        } else {
            match = object.text.find(other) != std::string::npos;
        }
        frame.generalPurpose[0] = match ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "substringFromIndex:" || selector == "substringToIndex:") {
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        const size_t totalUnits =
            utf16OffsetForUtf8ByteOffset(object.text, object.text.size());
        std::string result;
        if (selector == "substringFromIndex:") {
            if (index <= totalUnits) {
                bool exact = false;
                const size_t byteIndex = utf8ByteOffsetForUtf16Offset(
                    object.text, index, exact);
                if (byteIndex <= object.text.size()) {
                    result = object.text.substr(byteIndex);
                }
            }
        } else {
            const size_t clamped = std::min(index, totalUnits);
            bool exact = false;
            const size_t byteIndex = utf8ByteOffsetForUtf16Offset(
                object.text, clamped, exact);
            result = object.text.substr(
                0, std::min(byteIndex, object.text.size()));
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "substringWithRange:") {
        const size_t location = static_cast<size_t>(frame.generalPurpose[2]);
        const size_t length = static_cast<size_t>(frame.generalPurpose[3]);
        std::string result;
        size_t startByte = 0;
        size_t endByte = 0;
        if (foundationRegexRangeBytes(
                object.text, location, length, startByte, endByte)) {
            result = object.text.substr(startByte, endByte - startByte);
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "rangeOfString:" || selector == "rangeOfString:options:" ||
        selector == "rangeOfString:options:range:" ||
        selector == "rangeOfString:options:range:locale:") {
        std::string other;
        (void)argumentString(2, other);
        size_t searchStart = 0;
        size_t searchEnd = object.text.size();
        if (selector == "rangeOfString:options:range:" ||
            selector == "rangeOfString:options:range:locale:") {
            const size_t location = static_cast<size_t>(frame.generalPurpose[4]);
            const size_t length = static_cast<size_t>(frame.generalPurpose[5]);
            size_t startByte = 0;
            size_t endByte = 0;
            if (foundationRegexRangeBytes(
                    object.text, location, length, startByte, endByte)) {
                searchStart = startByte;
                searchEnd = endByte;
            } else {
                searchStart = object.text.size();
                searchEnd = object.text.size();
            }
        }
        size_t found = std::string::npos;
        if (!other.empty()) {
            found = object.text.find(other, searchStart);
            if (found != std::string::npos && found + other.size() > searchEnd) {
                found = std::string::npos;
            }
        } else if (searchStart <= searchEnd) {
            found = searchStart;
        }
        if (found == std::string::npos) {
            frame.generalPurpose[0] = kNSNotFound;
            frame.generalPurpose[1] = 0U;
        } else {
            const uint64_t location =
                utf16OffsetForUtf8ByteOffset(object.text, found);
            const uint64_t length =
                utf16OffsetForUtf8ByteOffset(
                    object.text, found + other.size()) - location;
            frame.generalPurpose[0] = location;
            frame.generalPurpose[1] = length;
        }
        return core::Status::ok();
    }
    if (selector == "rangeOfCharacterFromSet:" ||
        selector == "rangeOfCharacterFromSet:options:" ||
        selector == "rangeOfCharacterFromSet:options:range:") {
        std::vector<std::pair<uint32_t, uint32_t>> ranges;
        bool inverted = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::CharacterSet) {
                ranges = found->second.ranges;
                inverted = found->second.inverted;
            }
        }
        const auto contains = [&](unsigned char ch) {
            bool found = false;
            for (const auto& [first, last] : ranges) {
                if (ch >= first && ch <= last) {
                    found = true;
                    break;
                }
            }
            return inverted ? !found : found;
        };
        uint64_t options = 0;
        size_t start = 0;
        size_t end = object.text.size();
        if (selector == "rangeOfCharacterFromSet:options:" ||
            selector == "rangeOfCharacterFromSet:options:range:") {
            options = frame.generalPurpose[3];
        }
        if (selector == "rangeOfCharacterFromSet:options:range:") {
            const size_t location = static_cast<size_t>(frame.generalPurpose[4]);
            const size_t length = static_cast<size_t>(frame.generalPurpose[5]);
            size_t startByte = 0;
            size_t endByte = 0;
            if (foundationRegexRangeBytes(
                    object.text, location, length, startByte, endByte)) {
                start = startByte;
                end = endByte;
            } else {
                start = end = object.text.size();
            }
        }
        size_t match = std::string::npos;
        if (options & 4U) {  // NSBackwardsSearch
            for (size_t i = end; i > start; --i) {
                if (contains(static_cast<unsigned char>(object.text[i - 1]))) {
                    match = i - 1;
                    break;
                }
            }
        } else {
            for (size_t i = start; i < end; ++i) {
                if (contains(static_cast<unsigned char>(object.text[i]))) {
                    match = i;
                    break;
                }
            }
        }
        if (match == std::string::npos) {
            frame.generalPurpose[0] = kNSNotFound;
            frame.generalPurpose[1] = 0;
        } else {
            frame.generalPurpose[0] =
                utf16OffsetForUtf8ByteOffset(object.text, match);
            frame.generalPurpose[1] = 1;
        }
        return core::Status::ok();
    }
    if (selector == "lowercaseString" || selector == "uppercaseString") {
        std::string result = object.text;
        for (char& ch : result) {
            const unsigned char uch = static_cast<unsigned char>(ch);
            if (selector == "lowercaseString" && uch >= 'A' && uch <= 'Z') {
                ch = static_cast<char>(uch - 'A' + 'a');
            } else if (selector == "uppercaseString" && uch >= 'a' && uch <= 'z') {
                ch = static_cast<char>(uch - 'a' + 'A');
            }
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "componentsSeparatedByString:") {
        std::string separator;
        (void)argumentString(2, separator);
        std::vector<uint64_t> components;
        if (separator.empty()) {
            components.push_back(createString(object.text));
        } else {
            size_t start = 0;
            while (true) {
                const size_t separatorIndex = object.text.find(separator, start);
                const size_t end = separatorIndex == std::string::npos
                    ? object.text.size() : separatorIndex;
                components.push_back(createString(object.text.substr(start, end - start)));
                if (separatorIndex == std::string::npos) break;
                start = separatorIndex + separator.size();
            }
        }
        frame.generalPurpose[0] = createArray(std::move(components));
        return core::Status::ok();
    }
    if (selector == "pathComponents") {
        std::vector<uint64_t> components;
        size_t start = 0;
        if (!object.text.empty() && object.text.front() == '/') {
            components.push_back(createString("/"));
            while (start < object.text.size() && object.text[start] == '/') ++start;
        }
        while (start < object.text.size()) {
            const size_t slash = object.text.find('/', start);
            const size_t end = slash == std::string::npos ? object.text.size() : slash;
            if (end > start) {
                components.push_back(createString(object.text.substr(start, end - start)));
            }
            if (slash == std::string::npos) break;
            start = slash + 1;
        }
        frame.generalPurpose[0] = createArray(std::move(components));
        return core::Status::ok();
    }
    if (selector == "stringByReplacingOccurrencesOfString:withString:") {
        std::string target, replacement;
        (void)argumentString(2, target);
        (void)argumentString(3, replacement);
        std::string result = object.text;
        if (!target.empty()) {
            size_t position = 0;
            while ((position = result.find(target, position)) != std::string::npos) {
                result.replace(position, target.size(), replacement);
                position += replacement.size();
            }
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "stringByAppendingFormat:") {
        std::string format;
        (void)argumentString(2, format);
        frame.generalPurpose[0] = createString(
            object.text + formatStringWithGuestStackArguments(frame, format, frame.stackPointer));
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchCharacterSetMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "characterIsMember:") {
        const uint32_t character = static_cast<uint32_t>(
            frame.generalPurpose[2] & 0xffffU);
        frame.generalPurpose[0] = characterSetContains(object, character) ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "longCharacterIsMember:") {
        const uint32_t character = static_cast<uint32_t>(
            frame.generalPurpose[2] & 0xffffffffU);
        frame.generalPurpose[0] = characterSetContains(object, character) ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "invertedSet" || selector == "mutableCopy" ||
        selector == "mutableCopyWithZone:") {
        ObjectPayload copy = object;
        if (selector == "invertedSet") copy.inverted = !copy.inverted;
        frame.generalPurpose[0] = createCharacterSetObject(std::move(copy));
        return core::Status::ok();
    }
    if (selector == "isEqual:") {
        ObjectPayload other;
        bool found = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto entry = state().objects.find(frame.generalPurpose[2]);
                entry != state().objects.end() &&
                entry->second.kind == ObjectKind::CharacterSet) {
                other = entry->second;
                found = true;
            }
        }
        frame.generalPurpose[0] =
            found && other.inverted == object.inverted &&
                    other.ranges == object.ranges
                ? 1U : 0U;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchDataMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    auto readGuestData = [&](uint64_t address, uint64_t length)
        -> std::optional<std::string> {
        if (length > (1U << 24)) return std::nullopt;
        if (length == 0) return std::string();
        const auto* bytes = readableGuestBytes(
            frame, address, static_cast<size_t>(length));
        if (bytes == nullptr) return std::nullopt;
        return std::string(reinterpret_cast<const char*>(bytes),
                           static_cast<size_t>(length));
    };
    if (selector == "initWithBytes:length:" ||
        selector == "initWithBytesNoCopy:length:" ||
        selector == "initWithBytesNoCopy:length:freeWhenDone:") {
        const auto bytes = readGuestData(
            frame.generalPurpose[2], frame.generalPurpose[3]);
        frame.generalPurpose[0] = bytes.has_value()
            ? createDataObject(std::move(*bytes)) : 0;
        const bool freeSource =
            selector == "initWithBytesNoCopy:length:" ||
            (selector == "initWithBytesNoCopy:length:freeWhenDone:" &&
             frame.generalPurpose[4] != 0);
        if (freeSource) {
            releaseGuestNoCopyBuffer(frame.generalPurpose[2]);
        }
        return core::Status::ok();
    }
    if (selector == "initWithData:") {
        std::string bytes;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Data) {
                bytes = found->second.text;
            }
        }
        frame.generalPurpose[0] = createDataObject(std::move(bytes));
        return core::Status::ok();
    }
    if (selector == "initWithContentsOfFile:" ||
        selector == "initWithContentsOfURL:" ||
        selector == "initWithContentsOfFile:options:error:" ||
        selector == "initWithContentsOfURL:options:error:") {
        const std::string path =
            foundationPathArgument(frame, frame.generalPurpose[2]);
        const bool withError = selector.ends_with("options:error:");
        const uint64_t errorPointer =
            withError ? frame.generalPurpose[4] : 0;
        std::string bytes;
        const auto result = readFoundationFileData(path, bytes);
        if (result != FoundationFileReadResult::Ok) {
            frame.generalPurpose[0] = 0;
            if (result == FoundationFileReadResult::TooLarge) {
                clearFoundationGuestErrorPointer(frame, errorPointer);
            } else if (withError) {
                const int64_t code =
                    result == FoundationFileReadResult::NotFound ? 260 : 256;
                writeFoundationGuestErrorToken(frame, errorPointer, code);
            }
            return core::Status::ok();
        }
        const uint64_t data = createDataObject(std::move(bytes));
        if (data == 0) {
            frame.generalPurpose[0] = 0;
            if (withError) {
                writeFoundationGuestErrorToken(
                    frame, errorPointer, 256);
            }
            return core::Status::ok();
        }
        clearFoundationGuestErrorPointer(frame, errorPointer);
        frame.generalPurpose[0] = data;
        return core::Status::ok();
    }
    if (selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
        frame.generalPurpose[0] = createDataObject(object.text, true);
        return core::Status::ok();
    }
    if (selector == "length") {
        frame.generalPurpose[0] = object.text.size();
        return core::Status::ok();
    }
    if (selector == "bytes" || selector == "mutableBytes") {
        frame.generalPurpose[0] = object.utf8Address;
        return core::Status::ok();
    }
    if (selector == "enumerateByteRangesUsingBlock:" ||
        selector == "enumerateBytesUsingBlock:") {
        const uint64_t block = frame.generalPurpose[2];
        if (block == 0) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        uint64_t* stop = acquireEnumerationStop();
        if (stop == nullptr) {
            return core::Status::error(
                core::StatusCode::ResourceExhausted,
                "NSData enumeration nesting is too deep");
        }
        struct StopGuard {
            uint64_t* slot;
            ~StopGuard() { releaseEnumerationStop(slot); }
        } guard{stop};
        std::array<uint64_t, 8> arguments{};
        arguments[0] = object.utf8Address;
        arguments[1] = 0;
        arguments[2] = object.text.size();
        arguments[3] = reinterpret_cast<uint64_t>(stop);
        uint64_t ignored = 0;
        const auto status = invokeFoundationGuestBlock(
            frame, block, arguments, 4, ignored);
        if (!status) return status;
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    const auto replaceDataBytes = [&](std::string bytes) -> bool {
        auto& value = state();
        const size_t size = bytes.empty() ? 1U : bytes.size();
        const size_t aligned = (value.dataArenaOffset + 15U) & ~size_t{15U};
        if (aligned > value.dataArena.size() ||
            size > value.dataArena.size() - aligned) {
            return false;
        }
        std::lock_guard lock(value.mutex);
        const auto found = value.objects.find(receiver);
        if (found == value.objects.end() ||
            found->second.kind != ObjectKind::Data) {
            return false;
        }
        auto* destination = value.dataArena.data() + aligned;
        std::memset(destination, 0, size);
        if (!bytes.empty()) {
            std::memcpy(destination, bytes.data(), bytes.size());
        }
        value.dataArenaOffset = aligned + size;
        found->second.text = std::move(bytes);
        found->second.utf8Address = reinterpret_cast<uint64_t>(destination);
        return true;
    };
    const auto dataBytesForToken = [&](uint64_t token) -> std::optional<std::string> {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(token);
        if (found == state().objects.end() ||
            found->second.kind != ObjectKind::Data) {
            return std::nullopt;
        }
        return found->second.text;
    };
    if (selector == "initWithCapacity:" || selector == "initWithLength:") {
        if (selector == "initWithLength:") {
            const uint64_t length = frame.generalPurpose[2];
            if (length > (1U << 24) ||
                !replaceDataBytes(std::string(static_cast<size_t>(length), '\0'))) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "appendBytes:length:") {
        const auto bytes = readGuestData(
            frame.generalPurpose[2], frame.generalPurpose[3]);
        if (bytes.has_value()) {
            std::string combined = object.text;
            combined += *bytes;
            (void)replaceDataBytes(std::move(combined));
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "appendData:") {
        if (const auto other = dataBytesForToken(frame.generalPurpose[2]);
            other.has_value()) {
            std::string combined = object.text;
            combined += *other;
            (void)replaceDataBytes(std::move(combined));
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "setData:") {
        if (const auto other = dataBytesForToken(frame.generalPurpose[2]);
            other.has_value()) {
            (void)replaceDataBytes(*other);
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "setLength:") {
        const uint64_t length = frame.generalPurpose[2];
        if (length > (1U << 24)) return core::Status::ok();
        std::string resized = object.text;
        resized.resize(static_cast<size_t>(length), '\0');
        (void)replaceDataBytes(std::move(resized));
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "increaseLengthBy:") {
        const uint64_t extra = frame.generalPurpose[2];
        if (extra > (1U << 24) || object.text.size() + extra > (1U << 24)) {
            return core::Status::ok();
        }
        std::string resized = object.text;
        resized.append(static_cast<size_t>(extra), '\0');
        (void)replaceDataBytes(std::move(resized));
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "resetBytesInRange:") {
        const uint64_t location = frame.generalPurpose[2];
        const uint64_t length = frame.generalPurpose[3];
        if (location <= object.text.size()) {
            const size_t count = static_cast<size_t>(std::min<uint64_t>(
                length, object.text.size() - location));
            std::string bytes = object.text;
            std::memset(bytes.data() + location, 0, count);
            (void)replaceDataBytes(std::move(bytes));
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "replaceBytesInRange:withBytes:" ||
        selector == "replaceBytesInRange:withBytes:length:") {
        const uint64_t location = frame.generalPurpose[2];
        const uint64_t rangeLength = frame.generalPurpose[3];
        const uint64_t source = frame.generalPurpose[4];
        const uint64_t sourceLength = selector == "replaceBytesInRange:withBytes:length:"
            ? frame.generalPurpose[5] : rangeLength;
        const auto replacement = readGuestData(source, sourceLength);
        if (replacement.has_value() && location <= object.text.size()) {
            const size_t count = static_cast<size_t>(std::min<uint64_t>(
                rangeLength, object.text.size() - location));
            std::string bytes = object.text;
            bytes.replace(static_cast<size_t>(location), count, *replacement);
            (void)replaceDataBytes(std::move(bytes));
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "getBytes:length:") {
        const uint64_t destination = frame.generalPurpose[2];
        size_t length = static_cast<size_t>(frame.generalPurpose[3]);
        length = std::min(length, object.text.size());
        if (length != 0) {
            auto* out = writableGuestBytes(frame, destination, length);
            if (out == nullptr) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "NSData getBytes destination is not writable");
            }
            std::memcpy(out, object.text.data(), length);
        }
        return core::Status::ok();
    }
    if (selector == "getBytes:range:") {
        const uint64_t destination = frame.generalPurpose[2];
        const uint64_t location = frame.generalPurpose[3];
        const uint64_t requested = frame.generalPurpose[4];
        if (location <= object.text.size()) {
            const size_t length = static_cast<size_t>(std::min<uint64_t>(
                requested, object.text.size() - location));
            if (length != 0) {
                auto* out = writableGuestBytes(frame, destination, length);
                if (out == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "NSData getBytes:range: destination is not writable");
                }
                std::memcpy(out, object.text.data() + location, length);
            }
        }
        return core::Status::ok();
    }
    if (selector == "subdataWithRange:") {
        const uint64_t location = frame.generalPurpose[2];
        const uint64_t requested = frame.generalPurpose[3];
        if (location > object.text.size()) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const size_t length = static_cast<size_t>(std::min<uint64_t>(
            requested, object.text.size() - location));
        frame.generalPurpose[0] = createDataObject(
            object.text.substr(static_cast<size_t>(location), length));
        return core::Status::ok();
    }
    if (selector == "isEqualToData:") {
        bool equal = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Data) {
                equal = found->second.text == object.text;
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "writeToFile:atomically:" ||
        selector == "writeToURL:atomically:" ||
        selector == "writeToFile:options:error:" ||
        selector == "writeToURL:options:error:") {
        const bool withError = selector.ends_with("options:error:");
        const uint64_t errorPointer =
            withError ? frame.generalPurpose[4] : 0;
        const std::string path =
            foundationPathArgument(frame, frame.generalPurpose[2]);
        if (path.empty()) {
            if (withError) {
                writeFoundationGuestErrorToken(frame, errorPointer, 512);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::ofstream output(std::filesystem::path(hostPathForFoundationPath(path)),
                             std::ios::binary | std::ios::trunc);
        if (!output) {
            if (withError) {
                writeFoundationGuestErrorToken(frame, errorPointer, 512);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (!object.text.empty()) {
            output.write(object.text.data(),
                         static_cast<std::streamsize>(object.text.size()));
        }
        output.flush();
        if (!output) {
            if (withError) {
                writeFoundationGuestErrorToken(frame, errorPointer, 512);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        clearFoundationGuestErrorPointer(frame, errorPointer);
        frame.generalPurpose[0] = 1U;
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] = createString(
            "<NSData length=" + std::to_string(object.text.size()) + ">");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchNotificationMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithName:object:userInfo:" ||
        selector == "initWithName:object:") {
        std::string name;
        if (frame.generalPurpose[2] != 0) {
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], name);
        }
        const uint64_t objectToken = frame.generalPurpose[3];
        const uint64_t userInfo = selector == "initWithName:object:userInfo:"
            ? frame.generalPurpose[4] : 0;
        std::lock_guard lock(state().mutex);
        auto& payload = state().objects[receiver];
        payload.kind = ObjectKind::Notification;
        payload.text = std::move(name);
        payload.notificationObject = objectToken;
        payload.notificationUserInfo = userInfo;
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "name") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "object") {
        frame.generalPurpose[0] = object.notificationObject;
        return core::Status::ok();
    }
    if (selector == "userInfo") {
        frame.generalPurpose[0] = object.notificationUserInfo;
        return core::Status::ok();
    }
    if (selector == "description" || selector == "debugDescription") {
        frame.generalPurpose[0] = createString(
            "<NSNotification name=" + object.text + ">");
        return core::Status::ok();
    }
    if (selector == "isEqual:") {
        bool equal = receiver == frame.generalPurpose[2];
        if (!equal) {
            std::lock_guard lock(state().mutex);
            const auto other = state().objects.find(frame.generalPurpose[2]);
            if (other != state().objects.end() &&
                other->second.kind == ObjectKind::Notification) {
                equal = other->second.text == object.text &&
                        other->second.notificationObject ==
                            object.notificationObject &&
                        other->second.notificationUserInfo ==
                            object.notificationUserInfo;
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchNotificationCenterMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "addObserverForName:object:queue:usingBlock:") {
        const uint64_t nameToken = frame.generalPurpose[2];
        const uint64_t objectFilter = frame.generalPurpose[3];
        const uint64_t queue = frame.generalPurpose[4];
        const uint64_t block = frame.generalPurpose[5];
        const bool matchName = nameToken != 0;
        std::string name;
        if (matchName) {
            (void)win32FoundationStringValue(frame, nameToken, name);
        }
        const uint64_t token = createGenericTokenObject();
        if (token == 0) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        NotificationObserverEntry entry;
        entry.observer = token;
        entry.nameToken = nameToken;
        entry.objectFilter = objectFilter;
        entry.block = block;
        entry.queue = queue;
        entry.name = std::move(name);
        entry.matchName = matchName;
        entry.usesBlock = true;
        {
            std::lock_guard lock(state().mutex);
            state().notificationObservers[receiver].push_back(std::move(entry));
        }
        frame.generalPurpose[0] = token;
        return core::Status::ok();
    }
    if (selector == "addObserver:selector:name:object:" ||
        selector == "addObserver:selector:name:object:suspensionBehavior:") {
        const uint64_t observer = frame.generalPurpose[2];
        if (observer == 0) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const uint64_t selectorToken = frame.generalPurpose[3];
        const uint64_t nameToken = frame.generalPurpose[4];
        const uint64_t objectFilter = frame.generalPurpose[5];
        const bool matchName = nameToken != 0;
        std::string name;
        if (matchName) {
            (void)win32FoundationStringValue(frame, nameToken, name);
        }
        NotificationObserverEntry entry;
        entry.observer = observer;
        entry.selector = selectorToken;
        entry.nameToken = nameToken;
        entry.objectFilter = objectFilter;
        entry.name = std::move(name);
        entry.matchName = matchName;
        entry.usesBlock = false;
        {
            std::lock_guard lock(state().mutex);
            state().notificationObservers[receiver].push_back(std::move(entry));
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "removeObserver:") {
        const uint64_t observer = frame.generalPurpose[2];
        if (observer != 0) {
            std::lock_guard lock(state().mutex);
            const auto center = state().notificationObservers.find(receiver);
            if (center != state().notificationObservers.end()) {
                auto& entries = center->second;
                entries.erase(
                    std::remove_if(entries.begin(), entries.end(),
                        [&](const NotificationObserverEntry& entry) {
                            return entry.observer == observer;
                        }),
                    entries.end());
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "removeObserver:name:object:") {
        const uint64_t observer = frame.generalPurpose[2];
        if (observer == 0) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const uint64_t nameToken = frame.generalPurpose[3];
        const uint64_t objectFilter = frame.generalPurpose[4];
        const bool matchName = nameToken != 0;
        std::string name;
        if (matchName) {
            (void)win32FoundationStringValue(frame, nameToken, name);
        }
        std::lock_guard lock(state().mutex);
        const auto center = state().notificationObservers.find(receiver);
        if (center != state().notificationObservers.end()) {
            auto& entries = center->second;
            entries.erase(
                std::remove_if(entries.begin(), entries.end(),
                    [&](const NotificationObserverEntry& entry) {
                        if (entry.observer != observer) return false;
                        if (matchName &&
                            (!entry.matchName || entry.name != name)) {
                            return false;
                        }
                        if (objectFilter != 0 &&
                            entry.objectFilter != objectFilter) {
                            return false;
                        }
                        return true;
                    }),
                entries.end());
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "postNotification:" ||
        selector == "postNotificationName:object:" ||
        selector == "postNotificationName:object:userInfo:" ||
        selector == "postNotificationName:object:userInfo:deliverImmediately:" ||
        selector == "postNotificationName:object:userInfo:options:") {
        std::string postedName;
        uint64_t postedObject = 0;
        uint64_t postedUserInfo = 0;
        uint64_t deliveredNotification = 0;
        if (selector == "postNotification:") {
            deliveredNotification = frame.generalPurpose[2];
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(deliveredNotification);
            if (found != state().objects.end() &&
                found->second.kind == ObjectKind::Notification) {
                postedName = found->second.text;
                postedObject = found->second.notificationObject;
                postedUserInfo = found->second.notificationUserInfo;
            }
        } else {
            const uint64_t nameToken = frame.generalPurpose[2];
            (void)win32FoundationStringValue(frame, nameToken, postedName);
            postedObject = frame.generalPurpose[3];
            postedUserInfo =
                selector == "postNotificationName:object:"
                    ? 0 : frame.generalPurpose[4];
        }
        std::vector<NotificationObserverEntry> entries;
        {
            std::lock_guard lock(state().mutex);
            const auto center = state().notificationObservers.find(receiver);
            if (center != state().notificationObservers.end()) {
                entries = center->second;
            }
        }
        std::string postedObjectText;
        const bool postedObjectIsString = postedObject != 0 &&
            win32FoundationStringValue(frame, postedObject, postedObjectText);
        std::vector<NotificationObserverEntry> selected;
        for (auto& entry : entries) {
            if (entry.matchName && entry.name != postedName) continue;
            if (entry.objectFilter != 0) {
                if (postedObject == 0) continue;
                if (entry.objectFilter != postedObject) {
                    std::string filterText;
                    if (!postedObjectIsString ||
                        !win32FoundationStringValue(
                            frame, entry.objectFilter, filterText) ||
                        filterText != postedObjectText) {
                        continue;
                    }
                }
            }
            selected.push_back(std::move(entry));
        }
        if (selected.empty()) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (deliveredNotification == 0) {
            deliveredNotification = createNotificationObject(
                postedName, postedObject, postedUserInfo);
        }
        for (const auto& entry : selected) {
            uint64_t ignored = 0;
            if (entry.block != 0) {
                std::array<uint64_t, 8> userArguments{};
                userArguments[0] = deliveredNotification;
                const auto status = invokeFoundationGuestBlock(
                    frame, entry.block, userArguments, 1, ignored);
                if (!status) return status;
            } else if (entry.observer != 0 && entry.selector != 0) {
                std::array<uint64_t, 8> extraArguments{};
                extraArguments[0] = deliveredNotification;
                const auto status = invokeFoundationGuestSelector(
                    frame, entry.observer, entry.selector, extraArguments, 1,
                    ignored);
                if (!status) return status;
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "setSuspended:" || selector == "isSuspended") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] = createString("<NSNotificationCenter>");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchErrorMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "domain") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "code") {
        frame.generalPurpose[0] = static_cast<uint64_t>(object.integerValue);
        return core::Status::ok();
    }
    if (selector == "userInfo") {
        frame.generalPurpose[0] = object.associatedToken != 0
            ? object.associatedToken : createDictionary({});
        return core::Status::ok();
    }
    if (selector == "localizedDescription" ||
        selector == "localizedFailureReason" ||
        selector == "localizedRecoverySuggestion") {
        const char* key = selector == "localizedDescription"
            ? "NSLocalizedDescriptionKey"
            : (selector == "localizedFailureReason"
                   ? "NSLocalizedFailureReasonErrorKey"
                   : "NSLocalizedRecoverySuggestionErrorKey");
        uint64_t valueToken = 0;
        if (object.associatedToken != 0) {
            std::lock_guard lock(state().mutex);
            if (const auto dictionary = state().objects.find(object.associatedToken);
                dictionary != state().objects.end() &&
                dictionary->second.kind == ObjectKind::Dictionary) {
                if (const auto value = dictionary->second.keyedValues.find(key);
                    value != dictionary->second.keyedValues.end()) {
                    valueToken = value->second;
                }
            }
        }
        if (valueToken != 0) {
            std::string text;
            if (win32FoundationStringValue(frame, valueToken, text)) {
                frame.generalPurpose[0] = createString(std::move(text));
                return core::Status::ok();
            }
        }
        frame.generalPurpose[0] = selector == "localizedDescription"
            ? createString(object.text + " (" +
                           std::to_string(object.integerValue) + ")")
            : 0;
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] = createString(
            "<NSError domain=" + object.text + " code=" +
            std::to_string(object.integerValue) + ">");
        return core::Status::ok();
    }
    if (selector == "isEqual:") {
        bool equal = receiver == frame.generalPurpose[2];
        if (!equal) {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                other->second.kind == ObjectKind::Error) {
                equal = other->second.text == object.text &&
                        other->second.integerValue == object.integerValue;
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchExceptionMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "retain" ||
        selector == "autorelease" || selector == "copy" ||
        selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithName:reason:userInfo:") {
        std::string name;
        std::string reason;
        if (frame.generalPurpose[2] != 0) {
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], name);
        }
        if (frame.generalPurpose[3] != 0) {
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[3], reason);
        }
        std::lock_guard lock(state().mutex);
        auto& payload = state().objects[receiver];
        payload.kind = ObjectKind::Exception;
        payload.text = std::move(name);
        payload.valueBytes = std::move(reason);
        payload.associatedToken = frame.generalPurpose[4];
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "name") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "reason") {
        frame.generalPurpose[0] = createString(object.valueBytes);
        return core::Status::ok();
    }
    if (selector == "userInfo") {
        frame.generalPurpose[0] = object.associatedToken;
        return core::Status::ok();
    }
    if (selector == "raise" || selector == "rethrow") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "callStackReturnAddresses" ||
        selector == "callStackSymbols") {
        frame.generalPurpose[0] = createArray({});
        return core::Status::ok();
    }
    if (selector == "description" || selector == "debugDescription") {
        frame.generalPurpose[0] = createString(
            object.valueBytes.empty()
                ? object.text
                : object.text + ": " + object.valueBytes);
        return core::Status::ok();
    }
    if (selector == "hash") {
        frame.generalPurpose[0] =
            std::hash<std::string>{}(object.text + "\n" + object.valueBytes);
        return core::Status::ok();
    }
    if (selector == "isEqual:") {
        bool equal = receiver == frame.generalPurpose[2];
        if (!equal) {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                other->second.kind == ObjectKind::Exception) {
                equal = other->second.text == object.text &&
                        other->second.valueBytes == object.valueBytes &&
                        other->second.associatedToken == object.associatedToken;
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchScannerMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    auto setScannerState = [&](std::string text, int64_t location) {
        std::lock_guard lock(state().mutex);
        auto& payload = state().objects[receiver];
        payload.kind = ObjectKind::Scanner;
        payload.text = std::move(text);
        payload.integerValue = location;
    };
    auto setScanLocation = [&](int64_t location) {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Scanner) {
            found->second.integerValue = location;
        } else {
            auto& payload = state().objects[receiver];
            payload.kind = ObjectKind::Scanner;
            payload.text = object.text;
            payload.integerValue = location;
        }
    };
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithString:" || selector == "initWithString:locale:") {
        std::string text;
        if (frame.generalPurpose[2] != 0) {
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], text);
        }
        setScannerState(std::move(text), 0);
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "copy" || selector == "copyWithZone:" ||
        selector == "retain" || selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] = createString("<NSScanner>");
        return core::Status::ok();
    }
    if (selector == "caseSensitive" || selector == "locale") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "setCaseSensitive:" || selector == "setLocale:" ||
        selector == "setCharactersToBeSkipped:") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "charactersToBeSkipped") {
        frame.generalPurpose[0] = cachedCharacterSet(
            "whitespaceAndNewlineCharacterSet", [](ObjectPayload& payload) {
                addCharacterRange(payload, 0x09, 0x0d);
                addCharacterRange(payload, 0x20, 0x20);
                addCharacterRange(payload, 0x85, 0x85);
                addCharacterRange(payload, 0xa0, 0xa0);
                addCharacterRange(payload, 0x2000, 0x200a);
                addCharacterRange(payload, 0x2028, 0x2029);
            });
        return core::Status::ok();
    }
    const std::string& text = object.text;
    int64_t storedLocation = object.integerValue;
    if (storedLocation < 0) storedLocation = 0;
    if (static_cast<uint64_t>(storedLocation) > text.size()) {
        storedLocation = static_cast<int64_t>(text.size());
    }
    const size_t location = static_cast<size_t>(storedLocation);
    auto skipWhitespace = [&text](size_t position) {
        while (position < text.size() &&
               std::isspace(static_cast<unsigned char>(text[position])) != 0) {
            ++position;
        }
        return position;
    };
    auto writePointer = [&](uint64_t address, const void* value, size_t size) {
        if (address == 0 || size == 0) return false;
        auto* out = writableGuestBytes(frame, address, size);
        if (out == nullptr) return false;
        std::memcpy(out, value, size);
        return true;
    };
    auto writeObjectPointer = [&](uint64_t address, uint64_t token) {
        if (address == 0) return;
        (void)writePointer(address, &token, sizeof(token));
    };
    if (selector == "scanLocation") {
        frame.generalPurpose[0] =
            utf16OffsetForUtf8ByteOffset(text, location);
        return core::Status::ok();
    }
    if (selector == "setScanLocation:") {
        bool exact = false;
        const size_t byteOffset = utf8ByteOffsetForUtf16Offset(
            text, static_cast<size_t>(frame.generalPurpose[2]), exact);
        setScanLocation(static_cast<int64_t>(
            std::min(byteOffset, text.size())));
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "isAtEnd") {
        frame.generalPurpose[0] = location >= text.size() ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "scanInt:" || selector == "scanInteger:" ||
        selector == "scanLongLong:" || selector == "scanUnsignedLongLong:" ||
        selector == "scanHexInt:" || selector == "scanHexLongLong:" ||
        selector == "scanFloat:" || selector == "scanDouble:" ||
        selector == "scanHexFloat:" || selector == "scanHexDouble:") {
        const size_t start = skipWhitespace(location);
        if (start >= text.size()) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const char* begin = text.c_str() + start;
        char* end = nullptr;
        const uint64_t destination = frame.generalPurpose[2];
        bool wrote = false;
        if (selector == "scanFloat:" || selector == "scanDouble:" ||
            selector == "scanHexFloat:" || selector == "scanHexDouble:") {
            const double value = std::strtod(begin, &end);
            if (end != begin) {
                if (selector == "scanFloat:" ||
                    selector == "scanHexFloat:") {
                    const float narrowed = static_cast<float>(value);
                    wrote = writePointer(
                        destination, &narrowed, sizeof(narrowed));
                } else {
                    wrote = writePointer(destination, &value, sizeof(value));
                }
            }
        } else if (selector == "scanInt:" || selector == "scanInteger:" ||
                   selector == "scanLongLong:") {
            const long long value = std::strtoll(begin, &end, 10);
            if (end != begin) {
                if (selector == "scanInt:") {
                    const int32_t narrowed = static_cast<int32_t>(value);
                    wrote = writePointer(
                        destination, &narrowed, sizeof(narrowed));
                } else {
                    const int64_t widened = static_cast<int64_t>(value);
                    wrote = writePointer(
                        destination, &widened, sizeof(widened));
                }
            }
        } else if (selector == "scanHexInt:") {
            const unsigned long long value = std::strtoull(begin, &end, 16);
            if (end != begin) {
                const uint32_t narrowed = static_cast<uint32_t>(value);
                wrote = writePointer(
                    destination, &narrowed, sizeof(narrowed));
            }
        } else if (selector == "scanHexLongLong:") {
            const unsigned long long value = std::strtoull(begin, &end, 16);
            if (end != begin) {
                const uint64_t widened = static_cast<uint64_t>(value);
                wrote = writePointer(
                    destination, &widened, sizeof(widened));
            }
        } else {  // scanUnsignedLongLong:
            const unsigned long long value = std::strtoull(begin, &end, 10);
            if (end != begin) {
                const uint64_t widened = static_cast<uint64_t>(value);
                wrote = writePointer(
                    destination, &widened, sizeof(widened));
            }
        }
        if (!wrote || end == begin) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const size_t consumed = static_cast<size_t>(end - begin);
        setScanLocation(static_cast<int64_t>(start + consumed));
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "scanDecimal:") {
        const size_t start = skipWhitespace(location);
        if (start >= text.size()) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const char* begin = text.c_str() + start;
        char* end = nullptr;
        (void)std::strtod(begin, &end);
        if (end == begin) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::uint8_t decimalBytes[20]{};
        if (!writePointer(frame.generalPurpose[2], decimalBytes,
                          sizeof(decimalBytes))) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        setScanLocation(static_cast<int64_t>(
            start + static_cast<size_t>(end - begin)));
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "scanString:intoString:") {
        std::string target;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2],
                                        target)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const size_t start = skipWhitespace(location);
        if (text.size() - start >= target.size() &&
            text.compare(start, target.size(), target) == 0) {
            setScanLocation(static_cast<int64_t>(start + target.size()));
            if (frame.generalPurpose[3] != 0) {
                writeObjectPointer(frame.generalPurpose[3],
                                   createString(target));
            }
            frame.generalPurpose[0] = 1;
        } else {
            frame.generalPurpose[0] = 0;
        }
        return core::Status::ok();
    }
    if (selector == "scanCharactersFromSet:intoString:" ||
        selector == "scanUpToCharactersFromSet:intoString:") {
        ObjectPayload set;
        bool foundSet = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto entry = state().objects.find(frame.generalPurpose[2]);
                entry != state().objects.end() &&
                entry->second.kind == ObjectKind::CharacterSet) {
                set = entry->second;
                foundSet = true;
            }
        }
        if (!foundSet) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const bool fromSet = selector == "scanCharactersFromSet:intoString:";
        size_t cursor = fromSet ? skipWhitespace(location) : location;
        const size_t scanStart = cursor;
        if (cursor < text.size()) {
            while (cursor < text.size()) {
                const size_t previous = cursor;
                uint32_t codePoint = 0;
                (void)decodeUtf8CodePoint(text, cursor, codePoint);
                if (cursor <= previous) cursor = previous + 1;
                const bool member = characterSetContains(set, codePoint);
                if (fromSet ? !member : member) {
                    cursor = previous;
                    break;
                }
            }
        }
        if (fromSet && cursor == scanStart) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (!fromSet && cursor == scanStart) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        setScanLocation(static_cast<int64_t>(cursor));
        if (frame.generalPurpose[3] != 0) {
            writeObjectPointer(frame.generalPurpose[3],
                createString(text.substr(scanStart, cursor - scanStart)));
        }
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "scanUpToString:intoString:") {
        std::string target;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2],
                                        target)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        size_t end = text.find(target, location);
        if (end == std::string::npos) end = text.size();
        if (end == location) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        setScanLocation(static_cast<int64_t>(end));
        if (frame.generalPurpose[3] != 0) {
            writeObjectPointer(frame.generalPurpose[3],
                createString(text.substr(location, end - location)));
        }
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchOperationQueueMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "setMaxConcurrentOperationCount:") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end()) {
            found->second.scalarValue = static_cast<double>(
                static_cast<int64_t>(frame.generalPurpose[2]));
        }
        return core::Status::ok();
    }
    if (selector == "maxConcurrentOperationCount") {
        frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(
            object.scalarValue));
        return core::Status::ok();
    }
    if (selector == "setName:") {
        std::string name;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end()) {
            found->second.text = std::move(name);
        }
        return core::Status::ok();
    }
    if (selector == "name") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "setSuspended:") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end()) {
            found->second.inverted = frame.generalPurpose[2] != 0;
        }
        return core::Status::ok();
    }
    if (selector == "isSuspended") {
        frame.generalPurpose[0] = object.inverted ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "setQualityOfService:" ||
        selector == "setUnderlyingQueue:") {
        return core::Status::ok();
    }
    if (selector == "qualityOfService") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "addOperationWithBlock:" ||
        selector == "addBarrierBlock:") {
        const uint64_t block = frame.generalPurpose[2];
        if (block == 0) return core::Status::ok();
        uint64_t ignored = 0;
        return invokeFoundationGuestBlock(frame, block, {}, 0, ignored);
    }
    if (selector == "addOperation:" ||
        selector == "addOperations:waitUntilFinished:") {
        auto startOperation = [&](uint64_t operationToken) -> core::Status {
            if (operationToken == 0) return core::Status::ok();
            bool trackedOperation = false;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(operationToken);
                trackedOperation = found != state().objects.end() &&
                    found->second.kind == ObjectKind::Operation;
            }
            if (trackedOperation) {
                return runFoundationOperation(frame, operationToken);
            }
            uint64_t ignored = 0;
            std::array<uint64_t, 8> callArguments{};
            return invokeFoundationGuestSelector(
                frame, operationToken, objc::internSelector("start"),
                callArguments, 0, ignored);
        };
        if (selector == "addOperation:") {
            return startOperation(frame.generalPurpose[2]);
        }
        std::vector<uint64_t> operations;
        {
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(frame.generalPurpose[2]);
            if (found != state().objects.end() &&
                (found->second.kind == ObjectKind::Array ||
                 found->second.kind == ObjectKind::Set)) {
                operations = found->second.values;
            }
        }
        for (const uint64_t operationToken : operations) {
            const auto status = startOperation(operationToken);
            if (!status) return status;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "waitUntilAllOperationsAreFinished" ||
        selector == "cancelAllOperations") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "operationCount") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchFastEnumeration(
    exec::AArch64GuestServiceCallFrame& frame,
    const std::vector<uint64_t>& values) {
    const uint64_t stateAddress = frame.generalPurpose[2];
    const uint64_t objectsAddress = frame.generalPurpose[3];
    const uint64_t capacity = frame.generalPurpose[4];
    auto* state = writableGuestBytes(frame, stateAddress, 64);
    if (state == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "NSFastEnumerationState is not writable");
    }
    uint64_t index = 0;
    std::memcpy(&index, state, sizeof(index));
    const uint64_t remaining = index < values.size()
        ? static_cast<uint64_t>(values.size()) - index : 0;
    const uint64_t count = std::min(remaining, capacity);
    if (count != 0) {
        auto* destination = writableGuestBytes(
            frame, objectsAddress, static_cast<size_t>(count) * sizeof(uint64_t));
        if (destination == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "NSFastEnumeration objects buffer is not writable");
        }
        std::memcpy(destination, values.data() + static_cast<size_t>(index),
                    static_cast<size_t>(count) * sizeof(uint64_t));
    }
    index += count;
    const uint64_t itemsPointer = count == 0 ? 0 : objectsAddress;
    const uint64_t mutationsPointer = stateAddress + 24;
    std::memcpy(state, &index, sizeof(index));
    std::memcpy(state + 8, &itemsPointer, sizeof(itemsPointer));
    std::memcpy(state + 16, &mutationsPointer, sizeof(mutationsPointer));
    frame.generalPurpose[0] = count;
    return core::Status::ok();
}

int foundationCompareObjects(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t left,
    uint64_t right, uint64_t selectorToken) {
    if (left == right) return 0;
    std::string leftText;
    std::string rightText;
    if (win32FoundationStringValue(frame, left, leftText) &&
        win32FoundationStringValue(frame, right, rightText)) {
        const std::string_view name = objc::selectorName(selectorToken);
        bool caseInsensitive = name.find("caseInsensitive") != std::string_view::npos ||
                               name.find("localizedStandard") != std::string_view::npos;
        if (caseInsensitive) {
            std::transform(leftText.begin(), leftText.end(), leftText.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            std::transform(rightText.begin(), rightText.end(), rightText.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        }
        const int result = leftText.compare(rightText);
        return result < 0 ? -1 : (result > 0 ? 1 : 0);
    }
    if (left == 0) return -1;
    if (right == 0) return 1;
    const uint64_t selector = selectorToken != 0
        ? selectorToken : objc::internSelector("compare:");
    std::array<uint64_t, 8> extraArguments{};
    extraArguments[0] = right;
    uint64_t raw = 0;
    const core::Status status = invokeFoundationGuestSelector(
        frame, left, selector, extraArguments, 1, raw);
    if (status) {
        const int64_t signedResult = static_cast<int64_t>(raw);
        return signedResult < 0 ? -1 : (signedResult > 0 ? 1 : 0);
    }
    return 0;
}

bool foundationGetField(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t object,
    const std::string& key, uint64_t& result) {
    result = 0;
    if (object == 0 || key.empty()) return false;
    if (key == "self" || key == "SELF") {
        result = object;
        return true;
    }
    bool mapAcrossCollection = false;
    bool collectionIsSet = false;
    std::vector<uint64_t> collectionValues;
    {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(object);
            found != state().objects.end()) {
            if (found->second.kind == ObjectKind::Dictionary) {
                if (const auto value = found->second.keyedValues.find(key);
                    value != found->second.keyedValues.end()) {
                    result = value->second;
                    return true;
                }
                return false;
            }
            if (found->second.kind == ObjectKind::Array ||
                found->second.kind == ObjectKind::Set) {
                mapAcrossCollection = true;
                collectionIsSet = found->second.kind == ObjectKind::Set;
                collectionValues = found->second.values;
            }
        }
    }
    if (mapAcrossCollection) {
        std::vector<uint64_t> mapped;
        mapped.reserve(collectionValues.size());
        for (const uint64_t element : collectionValues) {
            uint64_t field = 0;
            (void)foundationGetField(frame, element, key, field);
            mapped.push_back(field);
        }
        result = collectionIsSet
            ? createSet(std::move(mapped), false)
            : createArray(std::move(mapped));
        return true;
    }
    std::string capitalized = key;
    if (!capitalized.empty()) {
        capitalized[0] = static_cast<char>(std::toupper(
            static_cast<unsigned char>(capitalized[0])));
    }
    uint64_t classToken = 0;
    if (!objc::windowsHostObjectClass(object, classToken)) {
        if (const auto* bytes = readableGuestBytes(frame, object, sizeof(classToken));
            bytes != nullptr) {
            std::memcpy(&classToken, bytes, sizeof(classToken));
        }
    }
    for (const std::string getter : {key, "is" + capitalized, "get" + capitalized}) {
        const uint64_t selector = objc::internSelector(getter);
        auto sendMethod = [&](const objc::ObjectiveCMethodResolution& method) -> bool {
            uint64_t raw = 0;
            if (method.blockImplementation != 0) {
                std::array<uint64_t, 8> userArguments{};
                userArguments[0] = object;
                if (!invokeFoundationGuestBlock(
                        frame, method.blockImplementation, userArguments, 1, raw)) {
                    return false;
                }
            } else if (method.hostDispatch) {
                auto localFrame = frame;
                localFrame.generalPurpose = {};
                localFrame.vectors = {};
                localFrame.generalPurpose[0] = object;
                localFrame.generalPurpose[1] = selector;
                bool localHandled = false;
                const auto status =
                    dispatchWin32FoundationMessage(localFrame, localHandled);
                if (!status || !localHandled) return false;
                raw = localFrame.generalPurpose[0];
            } else if (method.hostStub) {
                raw = 0;
            } else if (method.implementation != 0) {
                std::array<uint64_t, 8> arguments{};
                arguments[0] = object;
                arguments[1] = selector;
                if (!invokeFoundationGuestFunction(
                        method.implementation, arguments, 2, raw)) {
                    return false;
                }
            } else {
                return false;
            }
            result = raw;
            return true;
        };
        if (const auto method =
                objc::resolveWindowsHostMethod(object, selector);
            method.has_value() && sendMethod(*method)) {
            return true;
        }
        if (classToken != 0) {
            if (const auto method =
                    objc::resolveMethod(classToken, selector, false);
                method.has_value() && sendMethod(*method)) {
                return true;
            }
        }
    }
    if (classToken == 0) return false;
    uint64_t ivar = objc::windowsClassGetInstanceVariable(classToken, "_" + key);
    if (ivar == 0) ivar = objc::windowsClassGetInstanceVariable(classToken, key);
    uint64_t offset = 0;
    if (ivar == 0 || !objc::windowsGuestIvarOffset(ivar, offset)) return false;
    if (const auto* bytes = readableGuestBytes(frame, object + offset, sizeof(result));
        bytes != nullptr) {
        std::memcpy(&result, bytes, sizeof(result));
        return true;
    }
    return false;
}

bool foundationResolveKeyPath(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t object,
    const std::string& key, uint64_t& result) {
    result = 0;
    if (key.empty() || key == "SELF") {
        result = object;
        return true;
    }
    uint64_t current = object;
    size_t start = 0;
    while (start <= key.size()) {
        const size_t separator = key.find('.', start);
        const size_t end = separator == std::string::npos
            ? key.size() : separator;
        const std::string component = key.substr(start, end - start);
        if (component.empty()) return false;
        uint64_t next = 0;
        if (!foundationGetField(frame, current, component, next)) {
            return false;
        }
        current = next;
        result = next;
        if (separator == std::string::npos) return true;
        start = separator + 1;
    }
    return false;
}

bool foundationNumericSortValue(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t token,
    double& value) {
    (void)frame;
    (void)token;
    value = 0.0;
    if (token == 0) return false;
    std::string text;
    bool isNumber = false;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(token);
        if (found == state().objects.end() ||
            found->second.kind != ObjectKind::Number) {
            return false;
        }
        text = found->second.text;
        isNumber = true;
    }
    if (!isNumber) return false;
    char* end = nullptr;
    value = std::strtod(text.c_str(), &end);
    return end != nullptr && *end == '\0';
}

int foundationCompareSortValues(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t left,
    uint64_t right, uint64_t selectorToken) {
    if (left == right) return 0;
    if (left == 0) return -1;
    if (right == 0) return 1;
    std::string leftText;
    std::string rightText;
    const bool leftString = win32FoundationStringValue(frame, left, leftText);
    const bool rightString = win32FoundationStringValue(frame, right, rightText);
    if (leftString && rightString) {
        return foundationCompareObjects(frame, left, right, selectorToken);
    }
    double leftNumber = 0.0;
    double rightNumber = 0.0;
    const bool leftNumeric = foundationNumericSortValue(frame, left, leftNumber);
    const bool rightNumeric = foundationNumericSortValue(frame, right, rightNumber);
    if (leftNumeric && rightNumeric) {
        const bool leftNaN = std::isnan(leftNumber);
        const bool rightNaN = std::isnan(rightNumber);
        if (leftNaN || rightNaN) {
            if (leftNaN && rightNaN) return 0;
            return leftNaN ? 1 : -1;
        }
        return leftNumber < rightNumber ? -1 : (leftNumber > rightNumber ? 1 : 0);
    }
    return foundationCompareObjects(frame, left, right, selectorToken);
}

std::string trimFoundationPredicate(std::string_view text) {
    size_t start = 0;
    size_t end = text.size();
    while (start < end &&
           std::isspace(static_cast<unsigned char>(text[start]))) {
        ++start;
    }
    while (end > start &&
           std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return std::string(text.substr(start, end - start));
}

bool foundationPredicateCaseInsensitiveEquals(std::string_view left,
                                             std::string_view right) {
    if (left.size() != right.size()) return false;
    for (size_t index = 0; index < left.size(); ++index) {
        if (std::tolower(static_cast<unsigned char>(left[index])) !=
            std::tolower(static_cast<unsigned char>(right[index]))) {
            return false;
        }
    }
    return true;
}

bool foundationTokenString(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t token,
    std::string& text) {
    if (win32FoundationStringValue(frame, token, text)) return true;
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(token);
    if (found == state().objects.end()) return false;
    if (!found->second.text.empty() ||
        found->second.kind == ObjectKind::String) {
        text = found->second.text;
        return true;
    }
    if (found->second.kind == ObjectKind::Number) {
        text = found->second.text;
        return true;
    }
    if (found->second.kind == ObjectKind::Null) {
        text.clear();
        return false;
    }
    return false;
}

uint64_t foundationPredicateArgumentToken(
    const exec::AArch64GuestServiceCallFrame& frame,
    const std::vector<uint64_t>& arguments, size_t index) {
    if (index >= arguments.size()) return 0;
    uint64_t token = arguments[index];
    if (token == 0) return 0;
    // Numeric primitive variadic arguments are passed raw in stack slots.
    // Treat a value that is not a known object token as a number literal.
    bool isObject = false;
    {
        std::lock_guard lock(state().mutex);
        isObject = state().objects.find(token) != state().objects.end();
    }
    if (!isObject) {
        uint64_t isa = 0;
        if (readGuestScalar(frame, token, isa) &&
            objc::isWindowsHostClass(reinterpret_cast<void*>(isa))) {
            isObject = true;
        }
    }
    if (!isObject && token < (1ULL << 31)) {
        return createNumberObject(std::to_string(static_cast<int64_t>(token)));
    }
    return token;
}

std::string foundationPredicateSubstitute(
    const exec::AArch64GuestServiceCallFrame& frame, std::string_view format,
    const std::vector<uint64_t>& arguments) {
    std::string result;
    result.reserve(format.size() + 16);
    size_t argumentIndex = 0;
    for (size_t index = 0; index < format.size(); ++index) {
        const char ch = format[index];
        if (ch != '%' || index + 1 >= format.size()) {
            result.push_back(ch);
            continue;
        }
        ++index;
        if (format[index] == '%') {
            result.push_back('%');
            continue;
        }
        while (index < format.size() &&
               std::strchr("-+ #0'", format[index]) != nullptr) {
            ++index;
        }
        while (index < format.size() && format[index] >= '0' &&
               format[index] <= '9') {
            ++index;
        }
        if (index < format.size() && format[index] == '.') {
            ++index;
            while (index < format.size() && format[index] >= '0' &&
                   format[index] <= '9') {
                ++index;
            }
        }
        while (index < format.size() &&
               (format[index] == 'h' || format[index] == 'l' ||
                format[index] == 'j' || format[index] == 'z' ||
                format[index] == 't' || format[index] == 'L')) {
            ++index;
        }
        if (index >= format.size()) break;
        const char conversion = format[index];
        if (conversion == '@') {
            const size_t current = argumentIndex++;
            result.push_back('\x01');
            result += std::to_string(current);
            result.push_back('\x02');
        } else if (conversion == 'K' || conversion == 'k') {
            const size_t current = argumentIndex++;
            const uint64_t token =
                foundationPredicateArgumentToken(frame, arguments, current);
            std::string key;
            (void)foundationTokenString(frame, token, key);
            result += key;
        } else if (std::strchr("diuoxXfFeEgGaAcCsSp", conversion) != nullptr) {
            const size_t current = argumentIndex++;
            const uint64_t token =
                current < arguments.size() ? arguments[current] : 0;
            std::string text;
            if (conversion == 's' || conversion == 'S') {
                if (readFoundationGuestCString(frame, token, text)) {
                    result.push_back('"');
                    result += text;
                    result.push_back('"');
                } else {
                    result += "\"\"";
                }
            } else if (foundationTokenString(frame, token, text) &&
                       std::strchr("fFeEgG", conversion) != nullptr) {
                result += text;
            } else if (conversion == 'c') {
                const char value = static_cast<char>(token & 0xffU);
                result.push_back('"');
                result.push_back(value);
                result.push_back('"');
            } else {
                if (token > 0x7fffffffULL &&
                    token >= 0xffffffff00000000ULL) {
                    result += std::to_string(static_cast<int64_t>(token));
                } else {
                    result += std::to_string(token);
                }
            }
        } else {
            result.push_back('%');
            result.push_back(conversion);
        }
    }
    return result;
}

bool foundationPredicateSplit(
    std::string_view text, std::string_view keyword,
    std::vector<std::string>& parts) {
    parts.clear();
    bool inQuote = false;
    char quote = 0;
    int depth = 0;
    bool escaped = false;
    size_t start = 0;
    for (size_t index = 0; index < text.size(); ++index) {
        const char ch = text[index];
        if (escaped) {
            escaped = false;
            continue;
        }
        if (ch == '\\' && inQuote) {
            escaped = true;
            continue;
        }
        if (inQuote) {
            if (ch == quote) inQuote = false;
            continue;
        }
        if (ch == '"' || ch == '\'') {
            inQuote = true;
            quote = ch;
            continue;
        }
        if (ch == '(' || ch == '{' || ch == '[') {
            ++depth;
            continue;
        }
        if (ch == ')' || ch == '}' || ch == ']') {
            --depth;
            continue;
        }
        if (depth != 0) continue;
        if (index + keyword.size() > text.size()) continue;
        bool matches = true;
        for (size_t offset = 0; offset < keyword.size(); ++offset) {
            if (std::toupper(static_cast<unsigned char>(text[index + offset])) !=
                std::toupper(static_cast<unsigned char>(keyword[offset]))) {
                matches = false;
                break;
            }
        }
        if (!matches) continue;
        const bool leftBoundary =
            index == 0 ||
            std::isspace(static_cast<unsigned char>(text[index - 1])) ||
            text[index - 1] == ')';
        const size_t after = index + keyword.size();
        const bool rightBoundary =
            after >= text.size() ||
            std::isspace(static_cast<unsigned char>(text[after])) ||
            text[after] == '(';
        if (!leftBoundary || !rightBoundary) continue;
        parts.push_back(trimFoundationPredicate(text.substr(start, index - start)));
        index = after - 1;
        start = after;
    }
    if (parts.empty()) return false;
    parts.push_back(trimFoundationPredicate(text.substr(start)));
    return true;
}

bool foundationEvaluatePredicateExpression(
    const exec::AArch64GuestServiceCallFrame& frame, std::string_view expression,
    uint64_t object, const std::vector<uint64_t>& arguments, int depth);

uint64_t foundationPredicateOperand(
    const exec::AArch64GuestServiceCallFrame& frame, std::string_view operand,
    uint64_t object, const std::vector<uint64_t>& arguments, int depth) {
    const std::string text = trimFoundationPredicate(operand);
    if (text.empty()) return 0;
    if (text.size() >= 2 &&
        ((text.front() == '"' && text.back() == '"') ||
         (text.front() == '\'' && text.back() == '\''))) {
        std::string unescaped;
        for (size_t index = 1; index + 1 < text.size(); ++index) {
            if (text[index] == '\\' && index + 2 < text.size()) {
                ++index;
                switch (text[index]) {
                    case 'n': unescaped.push_back('\n'); break;
                    case 'r': unescaped.push_back('\r'); break;
                    case 't': unescaped.push_back('\t'); break;
                    default: unescaped.push_back(text[index]); break;
                }
            } else {
                unescaped.push_back(text[index]);
            }
        }
        return createString(std::move(unescaped));
    }
    if (text.front() == '\x01' && text.back() == '\x02') {
        const size_t index = static_cast<size_t>(
            std::strtoull(text.c_str() + 1, nullptr, 10));
        return foundationPredicateArgumentToken(frame, arguments, index);
    }
    if (foundationPredicateCaseInsensitiveEquals(text, "nil") ||
        foundationPredicateCaseInsensitiveEquals(text, "null") ||
        foundationPredicateCaseInsensitiveEquals(text, "NULL")) {
        return 0;
    }
    if (foundationPredicateCaseInsensitiveEquals(text, "YES") ||
        foundationPredicateCaseInsensitiveEquals(text, "TRUE")) {
        return createNumberObject("1");
    }
    if (foundationPredicateCaseInsensitiveEquals(text, "NO") ||
        foundationPredicateCaseInsensitiveEquals(text, "FALSE")) {
        return createNumberObject("0");
    }
    bool numeric = !text.empty();
    for (const char ch : text) {
        if (!(std::isdigit(static_cast<unsigned char>(ch)) || ch == '-' ||
              ch == '+' || ch == '.' || ch == 'e' || ch == 'E')) {
            numeric = false;
            break;
        }
    }
    if (numeric) return createNumberObject(text);
    if (text == "SELF") return object;
    uint64_t result = 0;
    if (foundationResolveKeyPath(frame, object, text, result)) {
        return result;
    }
    if (text == "self" || text == "description") {
        uint64_t captured = 0;
        std::array<uint64_t, 8> callArguments{};
        const uint64_t selector = objc::internSelector(text == "self" ? "self" : "description");
        (void)depth;
        if (invokeFoundationGuestSelector(frame, object, selector,
                                          callArguments, 0, captured)) {
            return captured;
        }
        return object;
    }
    return 0;
}

bool foundationPredicateOperandText(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t token,
    std::string& text) {
    if (foundationTokenString(frame, token, text)) return true;
    if (token == 0) {
        text.clear();
        return false;
    }
    double number = 0.0;
    if (foundationNumericSortValue(frame, token, number)) {
        text = formatFoundationValue(number);
        return true;
    }
    return false;
}

bool foundationPredicateStringContains(std::string_view left,
                                       std::string_view right, bool ci) {
    if (right.empty()) return true;
    if (right.size() > left.size()) return false;
    for (size_t index = 0; index + right.size() <= left.size(); ++index) {
        bool match = true;
        for (size_t offset = 0; offset < right.size(); ++offset) {
            char a = left[index + offset];
            char b = right[offset];
            if (ci) {
                a = static_cast<char>(std::tolower(static_cast<unsigned char>(a)));
                b = static_cast<char>(std::tolower(static_cast<unsigned char>(b)));
            }
            if (a != b) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

bool foundationEvaluatePredicateComparison(
    const exec::AArch64GuestServiceCallFrame& frame, std::string_view leftText,
    std::string_view opText, std::string_view rightText, uint64_t object,
    const std::vector<uint64_t>& arguments, int depth) {
    std::string op(opText);
    bool caseInsensitive = false;
    if (op.size() >= 3 && op[op.size() - 3] == '[' &&
        op[op.size() - 1] == ']') {
        const char modifier = static_cast<char>(std::tolower(
            static_cast<unsigned char>(op[op.size() - 2])));
        if (modifier == 'c') caseInsensitive = true;
        op.erase(op.size() - 3);
    } else if (foundationPredicateCaseInsensitiveEquals(op, "contains[c]")) {
        op = "CONTAINS";
        caseInsensitive = true;
    }
    const uint64_t left = foundationPredicateOperand(
        frame, leftText, object, arguments, depth);
    const uint64_t right = foundationPredicateOperand(
        frame, rightText, object, arguments, depth);
    if (op == "==" || op == "=") {
        return foundationObjectsEqual(frame, left, right);
    }
    if (op == "!=" || op == "<>") {
        return !foundationObjectsEqual(frame, left, right);
    }
    if (op == "<" || op == "<=" || op == ">" || op == ">=") {
        const uint64_t compareSelector = objc::internSelector(
            caseInsensitive ? "caseInsensitiveCompare:" : "compare:");
        const int comparison =
            foundationCompareSortValues(frame, left, right, compareSelector);
        if (op == "<") return comparison < 0;
        if (op == "<=") return comparison <= 0;
        if (op == ">") return comparison > 0;
        return comparison >= 0;
    }
    std::string opUpper = op;
    std::transform(opUpper.begin(), opUpper.end(), opUpper.begin(),
                   [](unsigned char ch) {
                       return static_cast<char>(std::toupper(ch));
                   });
    if (opUpper == "IN") {
        std::vector<uint64_t> values;
        bool isCollection = false;
        {
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(right);
            if (found != state().objects.end() &&
                (found->second.kind == ObjectKind::Array ||
                 found->second.kind == ObjectKind::Set)) {
                values = found->second.values;
                isCollection = true;
            }
        }
        if (isCollection) {
            for (const uint64_t value : values) {
                if (foundationObjectsEqual(frame, left, value)) return true;
            }
            return false;
        }
        std::string leftString;
        std::string rightString;
        if (foundationPredicateOperandText(frame, left, leftString) &&
            foundationPredicateOperandText(frame, right, rightString)) {
            return foundationPredicateStringContains(
                rightString, leftString, caseInsensitive);
        }
        return false;
    }
    std::string leftString;
    std::string rightString;
    const bool haveStrings =
        foundationPredicateOperandText(frame, left, leftString) &&
        foundationPredicateOperandText(frame, right, rightString);
    if (!haveStrings) return false;
    if (opUpper == "CONTAINS") {
        return foundationPredicateStringContains(
            leftString, rightString, caseInsensitive);
    }
    if (opUpper == "BEGINSWITH") {
        if (rightString.size() > leftString.size()) return false;
        return foundationPredicateStringContains(
            leftString.substr(0, rightString.size()), rightString,
            caseInsensitive);
    }
    if (opUpper == "ENDSWITH") {
        if (rightString.size() > leftString.size()) return false;
        return foundationPredicateStringContains(
            leftString.substr(leftString.size() - rightString.size()),
            rightString, caseInsensitive);
    }
    if (opUpper == "LIKE" || opUpper == "MATCHES") {
        std::string pattern;
        if (opUpper == "LIKE") {
            pattern = "^";
            for (const char ch : rightString) {
                if (ch == '*') pattern += ".*";
                else if (ch == '?') pattern += ".";
                else if (std::strchr(".^$+()[]{}|\\", ch) != nullptr) {
                    pattern.push_back('\\');
                    pattern.push_back(ch);
                } else {
                    pattern.push_back(ch);
                }
            }
            pattern += "$";
        } else {
            pattern = rightString;
        }
        const auto regex = compileFoundationRegex(
            pattern, caseInsensitive ? 1U : 0U);
        if (!regex.has_value()) return false;
        try {
            return std::regex_search(leftString, *regex);
        } catch (const std::regex_error&) {
            return false;
        }
    }
    return false;
}

bool foundationFindPredicateOperator(std::string_view text, size_t& position,
                                     size_t& length) {
    static constexpr std::string_view kOperators[] = {
        "==", "!=", "<>", "<=", ">=", "<", ">",
        " CONTAINS[c] ", " CONTAINS ", " BEGINSWITH[c] ",
        " BEGINSWITH ", " ENDSWITH[c] ", " ENDSWITH ",
        " LIKE[c] ", " LIKE ", " MATCHES ", " IN "};
    bool inQuote = false;
    char quote = 0;
    int depth = 0;
    for (size_t index = 0; index < text.size(); ++index) {
        const char ch = text[index];
        if (inQuote) {
            if (ch == quote && (index == 0 || text[index - 1] != '\\')) {
                inQuote = false;
            }
            continue;
        }
        if (ch == '"' || ch == '\'') {
            inQuote = true;
            quote = ch;
            continue;
        }
        if (ch == '(' || ch == '[' || ch == '{') {
            ++depth;
            continue;
        }
        if (ch == ')' || ch == ']' || ch == '}') {
            --depth;
            continue;
        }
        if (depth != 0) continue;
        for (const auto candidate : kOperators) {
            if (index + candidate.size() > text.size()) continue;
            bool matches = true;
            for (size_t offset = 0; offset < candidate.size(); ++offset) {
                if (std::toupper(static_cast<unsigned char>(text[index + offset])) !=
                    std::toupper(static_cast<unsigned char>(candidate[offset]))) {
                    matches = false;
                    break;
                }
            }
            if (matches) {
                position = index;
                length = candidate.size();
                return true;
            }
        }
    }
    return false;
}

bool foundationEvaluatePredicateExpression(
    const exec::AArch64GuestServiceCallFrame& frame, std::string_view expression,
    uint64_t object, const std::vector<uint64_t>& arguments, int depth) {
    if (depth > 64) return false;
    std::string text = trimFoundationPredicate(expression);
    if (text.empty()) return false;
    while (text.size() >= 2 && text.front() == '(' &&
           text.back() == ')') {
        int nesting = 0;
        bool wraps = true;
        for (size_t index = 0; index < text.size(); ++index) {
            if (text[index] == '(') ++nesting;
            else if (text[index] == ')') {
                --nesting;
                if (nesting == 0 && index + 1 != text.size()) {
                    wraps = false;
                    break;
                }
            }
        }
        if (!wraps) break;
        text = trimFoundationPredicate(
            std::string_view(text).substr(1, text.size() - 2));
    }
    if (foundationPredicateCaseInsensitiveEquals(text, "TRUEPREDICATE")) {
        return true;
    }
    if (foundationPredicateCaseInsensitiveEquals(text, "FALSEPREDICATE")) {
        return false;
    }
    if (text.size() >= 4 &&
        foundationPredicateCaseInsensitiveEquals(
            std::string_view(text).substr(0, 3), "NOT") &&
        std::isspace(static_cast<unsigned char>(text[3]))) {
        return !foundationEvaluatePredicateExpression(
            frame, std::string_view(text).substr(3), object, arguments,
            depth + 1);
    }
    if (text.front() == '!') {
        return !foundationEvaluatePredicateExpression(
            frame, std::string_view(text).substr(1), object, arguments,
            depth + 1);
    }
    std::vector<std::string> parts;
    if (foundationPredicateSplit(text, " AND ", parts)) {
        for (const auto& part : parts) {
            if (!foundationEvaluatePredicateExpression(
                    frame, part, object, arguments, depth + 1)) {
                return false;
            }
        }
        return true;
    }
    if (foundationPredicateSplit(text, " OR ", parts)) {
        for (const auto& part : parts) {
            if (foundationEvaluatePredicateExpression(
                    frame, part, object, arguments, depth + 1)) {
                return true;
            }
        }
        return false;
    }
    size_t operatorPosition = 0;
    size_t operatorLength = 0;
    if (!foundationFindPredicateOperator(
            text, operatorPosition, operatorLength)) {
        const uint64_t value = foundationPredicateOperand(
            frame, text, object, arguments, depth);
        if (value == 0) return false;
        double number = 0.0;
        if (foundationNumericSortValue(frame, value, number)) {
            return number != 0.0;
        }
        std::string stringValue;
        if (foundationTokenString(frame, value, stringValue)) {
            return !stringValue.empty() && stringValue != "0" &&
                   !foundationPredicateCaseInsensitiveEquals(stringValue, "NO") &&
                   !foundationPredicateCaseInsensitiveEquals(stringValue, "false");
        }
        return true;
    }
    const std::string left =
        trimFoundationPredicate(std::string_view(text).substr(0, operatorPosition));
    const std::string op = trimFoundationPredicate(
        std::string_view(text).substr(operatorPosition, operatorLength));
    const std::string right = trimFoundationPredicate(
        std::string_view(text).substr(operatorPosition + operatorLength));
    return foundationEvaluatePredicateComparison(
        frame, left, op, right, object, arguments, depth);
}

bool foundationEvaluatePredicate(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t predicateToken,
    uint64_t object) {
    ObjectPayload payload;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(predicateToken);
        if (found == state().objects.end() ||
            found->second.kind != ObjectKind::Predicate) {
            return false;
        }
        payload = found->second;
    }
    if (payload.blockToken != 0) {
        std::array<uint64_t, 8> arguments{};
        arguments[0] = object;
        uint64_t raw = 0;
        if (!invokeFoundationGuestBlock(
                frame, payload.blockToken, arguments, 1, raw)) {
            return false;
        }
        return raw != 0;
    }
    if (payload.text == "__AND__" || payload.text == "__OR__" ||
        payload.text == "__NOT__") {
        auto evaluateSub = [&](uint64_t sub) {
            return foundationEvaluatePredicate(frame, sub, object);
        };
        if (payload.text == "__NOT__") {
            return payload.values.empty() || !evaluateSub(payload.values[0]);
        }
        if (payload.text == "__AND__") {
            for (const uint64_t sub : payload.values) {
                if (!evaluateSub(sub)) return false;
            }
            return true;
        }
        for (const uint64_t sub : payload.values) {
            if (evaluateSub(sub)) return true;
        }
        return false;
    }
    const std::string substituted =
        foundationPredicateSubstitute(frame, payload.text, payload.values);
    return foundationEvaluatePredicateExpression(
        frame, substituted, object, payload.values, 0);
}

uint64_t createPredicateBlockObject(uint64_t block) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Predicate;
    payload.blockToken = block;
    payload.valid = true;
    return createHostObjectWithPayload(state().nsPredicateClass,
                                       std::move(payload));
}

uint64_t createCompoundPredicateObject(std::string format,
                                       std::vector<uint64_t> subpredicates) {
    if (!ensureClasses()) return 0;
    ObjectPayload payload;
    payload.kind = ObjectKind::Predicate;
    payload.text = std::move(format);
    payload.values = std::move(subpredicates);
    payload.valid = true;
    return createHostObjectWithPayload(state().nsPredicateClass,
                                       std::move(payload));
}

core::Status dispatchArrayMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object,
    std::string_view selector,
    bool& handled) {
    handled = true;
    if (selector == "init" || selector == "initWithCapacity:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithContentsOfFile:" ||
        selector == "initWithContentsOfURL:") {
        const std::string path =
            foundationPathArgument(frame, frame.generalPurpose[2]);
        const uint64_t parsed = path.empty()
            ? 0 : readFoundationPlistObject(path, false);
        if (parsed == 0) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(parsed);
                other != state().objects.end() &&
                other->second.kind == ObjectKind::Array) {
                values = other->second.values;
            }
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                found->second.values = std::move(values);
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithObjects:") {
        std::vector<uint64_t> values = collectFoundationVariadicObjects(frame);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Array) {
            found->second.values = std::move(values);
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithObjects:count:") {
        const uint64_t objectsAddress = frame.generalPurpose[2];
        const uint64_t count = frame.generalPurpose[3];
        std::vector<uint64_t> values;
        if (count <= (1U << 20) && objectsAddress != 0 && count != 0) {
            const auto* bytes = readableGuestBytes(
                frame, objectsAddress,
                static_cast<size_t>(count) * sizeof(uint64_t));
            if (bytes != nullptr) {
                values.resize(static_cast<size_t>(count));
                std::memcpy(values.data(), bytes, values.size() * sizeof(uint64_t));
            }
        }
        if (traceFoundationPlugin()) {
            ObjectKind receiverKind = ObjectKind::Generic;
            bool known = false;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(receiver);
                    found != state().objects.end()) {
                    receiverKind = found->second.kind;
                    known = true;
                }
            }
            std::fprintf(stderr, "[MosaicPlugin] array initWithObjects:count: count=%llu addr=0x%llx parsed=%zu receiverKind=%d known=%d\n",
                         static_cast<unsigned long long>(count),
                         static_cast<unsigned long long>(objectsAddress),
                         values.size(), static_cast<int>(receiverKind), known ? 1 : 0);
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Array) {
            found->second.values = std::move(values);
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithArray:copyItems:") {
        const bool copyItems = frame.generalPurpose[3] != 0;
        (void)copyItems;
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() &&
            other->second.kind == ObjectKind::Array) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                found->second.values = other->second.values;
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithObject:") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Array) {
            found->second.values = {frame.generalPurpose[2]};
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "filteredArrayUsingPredicate:" ||
        selector == "filterUsingPredicate:") {
        const uint64_t predicateToken = frame.generalPurpose[2];
        std::vector<uint64_t> filtered;
        filtered.reserve(object.values.size());
        for (const uint64_t element : object.values) {
            if (foundationEvaluatePredicate(frame, predicateToken, element)) {
                filtered.push_back(element);
            }
        }
        if (selector == "filterUsingPredicate:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                found->second.values = std::move(filtered);
            }
            frame.generalPurpose[0] = receiver;
        } else {
            frame.generalPurpose[0] = createArray(std::move(filtered));
        }
        return core::Status::ok();
    }
    if (selector == "countByEnumeratingWithState:objects:count:") {
        return dispatchFastEnumeration(frame, object.values);
    }
    if (selector == "enumerateObjectsUsingBlock:" ||
        selector == "enumerateObjectsWithOptions:usingBlock:") {
        const uint64_t block = selector == "enumerateObjectsUsingBlock:"
            ? frame.generalPurpose[2] : frame.generalPurpose[3];
        uint64_t* stop = acquireEnumerationStop();
        if (stop == nullptr) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "NSArray enumeration nesting is too deep");
        }
        struct StopGuard {
            uint64_t* slot;
            ~StopGuard() { releaseEnumerationStop(slot); }
        } guard{stop};
        const std::vector<uint64_t> values = object.values;
        if (traceFoundationPlugin() && values.size() >= 100) {
            std::fprintf(stderr, "[MosaicPlugin] array enumerateObjectsUsingBlock size=%zu block=0x%llx\n",
                         values.size(), static_cast<unsigned long long>(block));
        }
        for (size_t index = 0; index < values.size(); ++index) {
            std::array<uint64_t, 8> arguments{};
            arguments[0] = values[index];
            arguments[1] = index;
            arguments[2] = reinterpret_cast<uint64_t>(stop);
            uint64_t ignored = 0;
            const auto status = invokeFoundationGuestBlock(
                frame, block, arguments, 3, ignored);
            if (!status) return status;
            if (*stop != 0) break;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "initWithArray:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() &&
            other->second.kind == ObjectKind::Array) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                found->second.values = other->second.values;
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
        frame.generalPurpose[0] = createArray(object.values, true);
        return core::Status::ok();
    }
    if (selector == "count") {
        frame.generalPurpose[0] = object.values.size();
        return core::Status::ok();
    }
    if (selector == "firstObject") {
        frame.generalPurpose[0] = object.values.empty() ? 0 : object.values.front();
        return core::Status::ok();
    }
    if (selector == "lastObject") {
        frame.generalPurpose[0] = object.values.empty() ? 0 : object.values.back();
        return core::Status::ok();
    }
    if (selector == "objectAtIndex:" || selector == "objectAtIndexedSubscript:") {
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        frame.generalPurpose[0] = index < object.values.size() ? object.values[index] : 0;
        return core::Status::ok();
    }
    if (selector == "addObject:") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            found->second.values.push_back(frame.generalPurpose[2]);
        }
        return core::Status::ok();
    }
    if (selector == "addObjectsFromArray:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() && other->second.kind == ObjectKind::Array) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() && found->second.kind == ObjectKind::Array) {
                found->second.values.insert(found->second.values.end(),
                                            other->second.values.begin(),
                                            other->second.values.end());
            }
        }
        return core::Status::ok();
    }
    if (selector == "insertObject:atIndex:") {
        const uint64_t value = frame.generalPurpose[2];
        const size_t index = static_cast<size_t>(frame.generalPurpose[3]);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            if (index <= values.size()) values.insert(values.begin() + static_cast<ptrdiff_t>(index), value);
        }
        return core::Status::ok();
    }
    if (selector == "replaceObjectAtIndex:withObject:") {
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        const uint64_t value = frame.generalPurpose[3];
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            if (index < values.size()) values[index] = value;
        }
        return core::Status::ok();
    }
    if (selector == "setObject:atIndexedSubscript:") {
        const uint64_t value = frame.generalPurpose[2];
        const size_t index = static_cast<size_t>(frame.generalPurpose[3]);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            if (index < values.size()) values[index] = value;
            else if (index == values.size()) values.push_back(value);
        }
        return core::Status::ok();
    }
    if (selector == "removeObjectAtIndex:") {
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            if (index < values.size()) values.erase(values.begin() + static_cast<ptrdiff_t>(index));
        }
        return core::Status::ok();
    }
    if (selector == "removeLastObject") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            if (!found->second.values.empty()) found->second.values.pop_back();
        }
        return core::Status::ok();
    }
    if (selector == "removeAllObjects") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            found->second.values.clear();
        }
        return core::Status::ok();
    }
    if (selector == "containsObject:" || selector == "indexOfObject:" ||
        selector == "indexOfObjectIdenticalTo:") {
        const uint64_t candidate = frame.generalPurpose[2];
        size_t index = 0;
        for (; index < object.values.size(); ++index) {
            if (selector == "indexOfObjectIdenticalTo:"
                    ? object.values[index] == candidate
                    : foundationObjectsEqual(frame, object.values[index], candidate)) {
                break;
            }
        }
        frame.generalPurpose[0] =
            selector == "containsObject:"
                ? (index < object.values.size() ? 1U : 0U)
                : (index < object.values.size()
                       ? static_cast<uint64_t>(index) : kNSNotFound);
        return core::Status::ok();
    }
    if (selector == "isEqualToArray:" || selector == "isEqual:") {
        std::vector<uint64_t> other;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                (found->second.kind == ObjectKind::Array ||
                 found->second.kind == ObjectKind::Set)) {
                other = found->second.values;
            }
        }
        bool equal = other.size() == object.values.size();
        if (equal) {
            for (size_t index = 0; index < other.size(); ++index) {
                if (!foundationObjectsEqual(
                        frame, other[index], object.values[index])) {
                    equal = false;
                    break;
                }
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "arrayByAddingObject:") {
        std::vector<uint64_t> values = object.values;
        values.push_back(frame.generalPurpose[2]);
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (selector == "arrayByAddingObjectsFromArray:") {
        std::vector<uint64_t> values = object.values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                (other->second.kind == ObjectKind::Array ||
                 other->second.kind == ObjectKind::Set)) {
                values.insert(values.end(), other->second.values.begin(),
                              other->second.values.end());
            }
        }
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (selector == "subarrayWithRange:") {
        const size_t location = static_cast<size_t>(frame.generalPurpose[2]);
        const size_t length = static_cast<size_t>(frame.generalPurpose[3]);
        std::vector<uint64_t> values;
        if (location < object.values.size()) {
            const size_t count = std::min(length, object.values.size() - location);
            values.assign(object.values.begin() + static_cast<ptrdiff_t>(location),
                          object.values.begin() + static_cast<ptrdiff_t>(location + count));
        }
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (selector == "componentsJoinedByString:") {
        std::string separator;
        if (frame.generalPurpose[2] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], separator);
        }
        std::string joined;
        for (size_t index = 0; index < object.values.size(); ++index) {
            if (index != 0) joined += separator;
            std::string component;
            if (!win32FoundationStringValue(frame, object.values[index], component)) {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(object.values[index]);
                    found != state().objects.end() &&
                    !found->second.text.empty()) {
                    component = found->second.text;
                }
            }
            joined += component;
        }
        frame.generalPurpose[0] = createString(std::move(joined));
        return core::Status::ok();
    }
    if (selector == "valueForKey:") {
        std::string key;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], key);
        std::vector<uint64_t> values;
        values.reserve(object.values.size());
        for (const uint64_t element : object.values) {
            uint64_t field = 0;
            (void)foundationGetField(frame, element, key, field);
            values.push_back(field);
        }
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (selector == "sortUsingSelector:" ||
        selector == "sortedArrayUsingSelector:") {
        const uint64_t compareSelector = frame.generalPurpose[2];
        std::vector<uint64_t> sorted = object.values;
        std::stable_sort(sorted.begin(), sorted.end(),
            [&](uint64_t left, uint64_t right) {
                return foundationCompareObjects(
                    frame, left, right, compareSelector) < 0;
            });
        if (selector == "sortUsingSelector:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                found->second.values = sorted;
            }
            frame.generalPurpose[0] = receiver;
        } else {
            frame.generalPurpose[0] = createArray(std::move(sorted));
        }
        return core::Status::ok();
    }
    if (selector == "sortedArrayUsingDescriptors:" ||
        selector == "sortUsingDescriptors:") {
        struct SortKey {
            std::string key;
            bool ascending = true;
            uint64_t selectorToken = 0;
        };
        std::vector<SortKey> descriptors;
        {
            std::lock_guard lock(state().mutex);
            if (const auto list = state().objects.find(frame.generalPurpose[2]);
                list != state().objects.end() &&
                list->second.kind == ObjectKind::Array) {
                for (const uint64_t descriptorToken : list->second.values) {
                    const auto descriptor = state().objects.find(descriptorToken);
                    if (descriptor == state().objects.end() ||
                        descriptor->second.kind != ObjectKind::SortDescriptor) {
                        continue;
                    }
                    descriptors.push_back(SortKey{
                        descriptor->second.text,
                        descriptor->second.ascending,
                        descriptor->second.selectorToken});
                }
            }
        }
        std::vector<uint64_t> sorted = object.values;
        std::stable_sort(sorted.begin(), sorted.end(),
            [&](uint64_t left, uint64_t right) {
                for (const auto& descriptor : descriptors) {
                    uint64_t leftField = 0;
                    uint64_t rightField = 0;
                    const bool leftFound = foundationResolveKeyPath(
                        frame, left, descriptor.key, leftField);
                    const bool rightFound = foundationResolveKeyPath(
                        frame, right, descriptor.key, rightField);
                    if (!leftFound) leftField = 0;
                    if (!rightFound) rightField = 0;
                    const int comparison = foundationCompareSortValues(
                        frame, leftField, rightField,
                        descriptor.selectorToken);
                    if (comparison != 0) {
                        return descriptor.ascending
                            ? comparison < 0 : comparison > 0;
                    }
                }
                return false;
            });
        if (selector == "sortUsingDescriptors:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                found->second.values = sorted;
            }
            frame.generalPurpose[0] = receiver;
        } else {
            frame.generalPurpose[0] = createArray(std::move(sorted));
        }
        return core::Status::ok();
    }
    if (selector == "sortedArrayUsingComparator:" ||
        selector == "sortUsingComparator:") {
        const uint64_t block = frame.generalPurpose[2];
        std::vector<uint64_t> sorted = object.values;
        if (block != 0) {
            core::Status error = core::Status::ok();
            std::stable_sort(sorted.begin(), sorted.end(),
                [&](uint64_t left, uint64_t right) {
                    if (!error) {
                        std::array<uint64_t, 8> arguments{};
                        arguments[0] = left;
                        arguments[1] = right;
                        uint64_t raw = 0;
                        error = invokeFoundationGuestBlock(
                            frame, block, arguments, 2, raw);
                        if (error) return false;
                        const int64_t comparison =
                            static_cast<int64_t>(raw);
                        return comparison < 0;
                    }
                    return false;
                });
            if (!error) return error;
        }
        if (selector == "sortUsingComparator:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                found->second.values = sorted;
            }
            frame.generalPurpose[0] = receiver;
        } else {
            frame.generalPurpose[0] = createArray(std::move(sorted));
        }
        return core::Status::ok();
    }
    if (selector == "removeObjectsInArray:") {
        std::vector<uint64_t> removed;
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                (other->second.kind == ObjectKind::Array ||
                 other->second.kind == ObjectKind::Set)) {
                removed = other->second.values;
            }
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                values = found->second.values;
            }
        }
        values.erase(std::remove_if(values.begin(), values.end(),
            [&](uint64_t value) {
                for (const uint64_t candidate : removed) {
                    if (foundationObjectsEqual(frame, value, candidate)) {
                        return true;
                    }
                }
                return false;
            }), values.end());
        if (traceFoundationPlugin()) {
            std::fprintf(stderr, "[MosaicPlugin] removeObjectsInArray receiver=%zu removed=%zu remain=%zu\n",
                         object.values.size(), removed.size(), values.size());
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            found->second.values = std::move(values);
        }
        return core::Status::ok();
    }
    if (selector == "objectsAtIndexes:") {
        std::vector<uint64_t> selected;
        std::vector<uint64_t> indices;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::IndexSet) {
                indices = found->second.values;
            }
        }
        for (const uint64_t index : indices) {
            if (index < object.values.size()) {
                selected.push_back(object.values[static_cast<size_t>(index)]);
            }
        }
        frame.generalPurpose[0] = createArray(std::move(selected));
        return core::Status::ok();
    }
    if (selector == "removeObjectsAtIndexes:") {
        std::vector<uint64_t> indices;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::IndexSet) {
                indices = found->second.values;
            }
        }
        std::vector<uint64_t> values;
        for (size_t index = 0; index < object.values.size(); ++index) {
            if (std::find(indices.begin(), indices.end(), index) == indices.end()) {
                values.push_back(object.values[index]);
            }
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            found->second.values = std::move(values);
        }
        return core::Status::ok();
    }
    if (selector == "removeObjectsInRange:") {
        const size_t location = static_cast<size_t>(frame.generalPurpose[2]);
        const size_t length = static_cast<size_t>(frame.generalPurpose[3]);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            if (location < values.size()) {
                const size_t end = std::min(values.size(), location + length);
                values.erase(values.begin() + static_cast<ptrdiff_t>(location),
                             values.begin() + static_cast<ptrdiff_t>(end));
            }
        }
        return core::Status::ok();
    }
    if (selector == "getObjects:range:") {
        const uint64_t destination = frame.generalPurpose[2];
        const size_t location = static_cast<size_t>(frame.generalPurpose[3]);
        const size_t requested = static_cast<size_t>(frame.generalPurpose[4]);
        if (location < object.values.size() && requested != 0) {
            const size_t count = std::min(requested, object.values.size() - location);
            if (auto* out = writableGuestBytes(
                    frame, destination, count * sizeof(uint64_t));
                out != nullptr) {
                std::memcpy(out, object.values.data() + location,
                            count * sizeof(uint64_t));
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "objectEnumerator") {
        frame.generalPurpose[0] = createEnumeratorObject(object.values);
        return core::Status::ok();
    }
    if (selector == "replaceObjectsAtIndexes:withObjects:") {
        std::vector<uint64_t> indices;
        std::vector<uint64_t> replacements;
        {
            std::lock_guard lock(state().mutex);
            if (const auto indexSet = state().objects.find(frame.generalPurpose[2]);
                indexSet != state().objects.end() &&
                indexSet->second.kind == ObjectKind::IndexSet) {
                indices = indexSet->second.values;
            }
            if (const auto other = state().objects.find(frame.generalPurpose[3]);
                other != state().objects.end() &&
                other->second.kind == ObjectKind::Array) {
                replacements = other->second.values;
            }
        }
        std::sort(indices.begin(), indices.end());
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            for (size_t i = 0; i < indices.size() && i < replacements.size(); ++i) {
                if (indices[i] < values.size()) {
                    values[static_cast<size_t>(indices[i])] = replacements[i];
                }
            }
        }
        return core::Status::ok();
    }
    if (selector == "reverseObjectEnumerator") {
        std::vector<uint64_t> reversed(object.values.rbegin(),
                                       object.values.rend());
        frame.generalPurpose[0] = createEnumeratorObject(std::move(reversed));
        return core::Status::ok();
    }
    if (selector == "setArray:") {
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            const auto other = state().objects.find(frame.generalPurpose[2]);
            if (other != state().objects.end() &&
                (other->second.kind == ObjectKind::Array ||
                 other->second.kind == ObjectKind::Set)) {
                values = other->second.values;
            }
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            found->second.values = std::move(values);
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "insertObjects:atIndexes:") {
        std::vector<uint64_t> additions;
        std::vector<uint64_t> indices;
        {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                other->second.kind == ObjectKind::Array) {
                additions = other->second.values;
            }
            if (const auto indexSet = state().objects.find(frame.generalPurpose[3]);
                indexSet != state().objects.end() &&
                indexSet->second.kind == ObjectKind::IndexSet) {
                indices = indexSet->second.values;
            }
        }
        std::sort(indices.begin(), indices.end());
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            auto& values = found->second.values;
            for (size_t i = 0; i < additions.size() && i < indices.size(); ++i) {
                const size_t index = std::min<size_t>(
                    static_cast<size_t>(indices[i]), values.size());
                values.insert(values.begin() + static_cast<ptrdiff_t>(index),
                              additions[i]);
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "enumerateObjectsAtIndexes:options:usingBlock:") {
        std::vector<uint64_t> indices;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::IndexSet) {
                indices = found->second.values;
            }
        }
        const uint64_t block = frame.generalPurpose[4];
        if (block != 0) {
            uint64_t* stop = acquireEnumerationStop();
            struct StopGuard {
                uint64_t* slot;
                ~StopGuard() { releaseEnumerationStop(slot); }
            } guard{stop};
            for (const uint64_t index : indices) {
                if (index >= object.values.size()) continue;
                std::array<uint64_t, 8> arguments{};
                arguments[0] = object.values[static_cast<size_t>(index)];
                arguments[1] = index;
                arguments[2] = reinterpret_cast<uint64_t>(stop);
                uint64_t ignored = 0;
                auto status = invokeFoundationGuestBlock(
                    frame, block, arguments, 3, ignored);
                if (!status) return status;
                if (stop == nullptr || *stop != 0) break;
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "indexOfObjectPassingTest:" ||
        selector == "indexOfObjectWithOptions:passingTest:") {
        const uint64_t block = selector == "indexOfObjectPassingTest:"
            ? frame.generalPurpose[2] : frame.generalPurpose[3];
        uint64_t result = kNSNotFound;
        if (block != 0) {
            uint64_t* stop = acquireEnumerationStop();
            struct StopGuard {
                uint64_t* slot;
                ~StopGuard() { releaseEnumerationStop(slot); }
            } guard{stop};
            for (size_t index = 0; index < object.values.size(); ++index) {
                std::array<uint64_t, 8> arguments{};
                arguments[0] = object.values[index];
                arguments[1] = index;
                arguments[2] = reinterpret_cast<uint64_t>(stop);
                uint64_t raw = 0;
                auto status = invokeFoundationGuestBlock(
                    frame, block, arguments, 3, raw);
                if (!status) return status;
                if (raw != 0) {
                    result = index;
                    break;
                }
                if (stop == nullptr || *stop != 0) break;
            }
        }
        frame.generalPurpose[0] = result;
        return core::Status::ok();
    }
    if (selector == "indexesOfObjectsPassingTest:" ||
        selector == "indexesOfObjectsWithOptions:passingTest:") {
        const uint64_t block = selector == "indexesOfObjectsPassingTest:"
            ? frame.generalPurpose[2] : frame.generalPurpose[3];
        std::vector<uint64_t> matched;
        if (block != 0) {
            uint64_t* stop = acquireEnumerationStop();
            struct StopGuard {
                uint64_t* slot;
                ~StopGuard() { releaseEnumerationStop(slot); }
            } guard{stop};
            for (size_t index = 0; index < object.values.size(); ++index) {
                std::array<uint64_t, 8> arguments{};
                arguments[0] = object.values[index];
                arguments[1] = index;
                arguments[2] = reinterpret_cast<uint64_t>(stop);
                uint64_t raw = 0;
                auto status = invokeFoundationGuestBlock(
                    frame, block, arguments, 3, raw);
                if (!status) return status;
                if (raw != 0) matched.push_back(index);
                if (stop == nullptr || *stop != 0) break;
            }
        }
        frame.generalPurpose[0] = createIndexSet(std::move(matched), true);
        return core::Status::ok();
    }
    if (selector == "indexOfObject:inSortedRange:options:usingComparator:") {
        const uint64_t candidate = frame.generalPurpose[2];
        const size_t rangeStart = static_cast<size_t>(frame.generalPurpose[3]);
        const size_t rangeLength = static_cast<size_t>(frame.generalPurpose[4]);
        const uint64_t options = frame.generalPurpose[5];
        const uint64_t comparator = frame.generalPurpose[6];
        const size_t rangeEnd = std::min(
            object.values.size(), rangeStart + rangeLength);
        uint64_t result = kNSNotFound;
        size_t insertion = rangeStart;
        for (size_t index = rangeStart; index < rangeEnd; ++index) {
            int comparison = 0;
            if (comparator != 0) {
                std::array<uint64_t, 8> arguments{};
                arguments[0] = candidate;
                arguments[1] = object.values[index];
                uint64_t raw = 0;
                auto status = invokeFoundationGuestBlock(
                    frame, comparator, arguments, 2, raw);
                if (!status) return status;
                comparison = static_cast<int>(static_cast<int64_t>(raw));
            } else {
                comparison = foundationCompareSortValues(
                    frame, candidate, object.values[index],
                    objc::internSelector("compare:"));
            }
            if (comparison == 0) {
                result = index;
                break;
            }
            if (comparison > 0) insertion = index + 1;
        }
        if (result == kNSNotFound && (options & 1024U) != 0) {
            result = insertion;
        }
        frame.generalPurpose[0] = result;
        return core::Status::ok();
    }
    if (selector == "sortWithOptions:usingComparator:") {
        const uint64_t block = frame.generalPurpose[3];
        std::vector<uint64_t> sorted = object.values;
        if (block != 0) {
            core::Status error = core::Status::ok();
            std::stable_sort(sorted.begin(), sorted.end(),
                [&](uint64_t left, uint64_t right) {
                    if (!error) {
                        std::array<uint64_t, 8> arguments{};
                        arguments[0] = left;
                        arguments[1] = right;
                        uint64_t raw = 0;
                        error = invokeFoundationGuestBlock(
                            frame, block, arguments, 2, raw);
                        if (error) return false;
                        return static_cast<int64_t>(raw) < 0;
                    }
                    return false;
                });
            if (!error) return error;
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Array) {
            found->second.values = std::move(sorted);
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "description" || selector == "descriptionWithLocale:") {
        std::string text = "(";
        for (size_t index = 0; index < object.values.size(); ++index) {
            if (index != 0) text += ", ";
            std::string part;
            (void)win32FoundationStringValue(
                frame, object.values[index], part);
            if (part.empty()) part = "<object>";
            text += part;
        }
        text += ")";
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

bool foundationObjectsEqual(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t left,
    uint64_t right) {
    if (left == right) return true;
    if (left == 0 || right == 0) return false;
    std::string leftText;
    std::string rightText;
    if (win32FoundationStringValue(frame, left, leftText) &&
        win32FoundationStringValue(frame, right, rightText)) {
        return leftText == rightText;
    }
    double leftNumber = 0.0;
    double rightNumber = 0.0;
    const bool leftNumeric =
        foundationNumericSortValue(frame, left, leftNumber);
    const bool rightNumeric =
        foundationNumericSortValue(frame, right, rightNumber);
    if (leftNumeric && rightNumeric) {
        if (std::isnan(leftNumber) || std::isnan(rightNumber)) {
            return std::isnan(leftNumber) && std::isnan(rightNumber);
        }
        return leftNumber == rightNumber;
    }
    ObjectKind leftKind = ObjectKind::Generic;
    ObjectKind rightKind = ObjectKind::Generic;
    std::string leftPayloadText;
    std::string rightPayloadText;
    bool haveLeft = false;
    bool haveRight = false;
    {
        std::lock_guard lock(state().mutex);
        const auto leftFound = state().objects.find(left);
        if (leftFound != state().objects.end()) {
            leftKind = leftFound->second.kind;
            leftPayloadText = leftFound->second.text;
            haveLeft = true;
        }
        const auto rightFound = state().objects.find(right);
        if (rightFound != state().objects.end()) {
            rightKind = rightFound->second.kind;
            rightPayloadText = rightFound->second.text;
            haveRight = true;
        }
    }
    if (haveLeft && haveRight && leftKind == rightKind) {
        if (leftKind == ObjectKind::Null) return true;
        if (leftKind == ObjectKind::UUID) {
            return leftPayloadText == rightPayloadText;
        }
        if (leftKind == ObjectKind::Number) {
            return leftPayloadText == rightPayloadText;
        }
    }
    if (left != 0 && right != 0) {
        std::array<uint64_t, 8> extraArguments{};
        extraArguments[0] = right;
        uint64_t raw = 0;
        const core::Status status = invokeFoundationGuestSelector(
            frame, left, objc::internSelector("isEqual:"),
            extraArguments, 1, raw);
        if (status) return raw != 0;
    }
    return false;
}

void rebuildCountedSetCounts(ObjectPayload& payload,
                             const std::vector<uint64_t>& incoming) {
    payload.values.clear();
    payload.objectCounts.clear();
    for (const uint64_t value : incoming) {
        if (auto found = payload.objectCounts.find(value);
            found != payload.objectCounts.end()) {
            ++found->second;
        } else {
            payload.objectCounts.emplace(value, 1);
            payload.values.push_back(value);
        }
    }
}

core::Status dispatchSetMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "filteredSetUsingPredicate:" ||
        selector == "filterUsingPredicate:") {
        const uint64_t predicateToken = frame.generalPurpose[2];
        std::vector<uint64_t> filtered;
        filtered.reserve(object.values.size());
        for (const uint64_t element : object.values) {
            if (foundationEvaluatePredicate(frame, predicateToken, element)) {
                filtered.push_back(element);
            }
        }
        if (selector == "filterUsingPredicate:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Set) {
                found->second.values = std::move(filtered);
            }
            frame.generalPurpose[0] = receiver;
        } else {
            const bool ordered = false;
            frame.generalPurpose[0] = createSet(
                std::move(filtered), false, ordered, object.countedSet);
        }
        return core::Status::ok();
    }
    if (selector == "countForObject:") {
        const uint64_t candidate = frame.generalPurpose[2];
        uint64_t matched = 0;
        bool found = false;
        for (const uint64_t value : object.values) {
            if (foundationObjectsEqual(frame, value, candidate)) {
                matched = value;
                found = true;
                break;
            }
        }
        if (!object.countedSet) {
            frame.generalPurpose[0] = found ? 1U : 0U;
            return core::Status::ok();
        }
        if (!found) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        int64_t count = 0;
        if (const auto entry = object.objectCounts.find(matched);
            entry != object.objectCounts.end()) {
            count = entry->second;
        } else if (const auto entry = object.objectCounts.find(candidate);
                   entry != object.objectCounts.end()) {
            count = entry->second;
        } else {
            count = 1;
        }
        frame.generalPurpose[0] = static_cast<uint64_t>(count);
        return core::Status::ok();
    }
    if (selector == "initWithObjects:") {
        std::vector<uint64_t> values = collectFoundationVariadicObjects(frame);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Set) {
            if (found->second.countedSet) {
                rebuildCountedSetCounts(found->second, values);
            } else {
                found->second.values = std::move(values);
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithObjects:count:") {
        const uint64_t objectsAddress = frame.generalPurpose[2];
        const uint64_t count = frame.generalPurpose[3];
        std::vector<uint64_t> values;
        if (count <= (1U << 20) && objectsAddress != 0 && count != 0) {
            const auto* bytes = readableGuestBytes(
                frame, objectsAddress,
                static_cast<size_t>(count) * sizeof(uint64_t));
            if (bytes != nullptr) {
                values.resize(static_cast<size_t>(count));
                std::memcpy(values.data(), bytes,
                            values.size() * sizeof(uint64_t));
            }
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Set) {
            if (found->second.countedSet) {
                rebuildCountedSetCounts(found->second, values);
            } else {
                found->second.values = std::move(values);
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "init" || selector == "initWithCapacity:" ||
        selector == "initWithSet:" || selector == "initWithArray:" ||
        selector == "initWithOrderedSet:") {
        if (selector != "init" && selector != "initWithCapacity:") {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                (other->second.kind == ObjectKind::Set ||
                 other->second.kind == ObjectKind::Array)) {
                if (const auto found = state().objects.find(receiver);
                    found != state().objects.end() &&
                    found->second.kind == ObjectKind::Set) {
                    if (found->second.countedSet) {
                        rebuildCountedSetCounts(found->second,
                                                other->second.values);
                    } else {
                        found->second.values = other->second.values;
                    }
                }
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "setSet:" || selector == "setArray:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() &&
            (other->second.kind == ObjectKind::Set ||
             other->second.kind == ObjectKind::Array)) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Set) {
                if (found->second.countedSet) {
                    rebuildCountedSetCounts(found->second, other->second.values);
                } else {
                    found->second.values = other->second.values;
                }
            }
        }
        return core::Status::ok();
    }
    if (selector == "countByEnumeratingWithState:objects:count:") {
        return dispatchFastEnumeration(frame, object.values);
    }
    if (selector == "copy" || selector == "copyWithZone:" ||
        selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
        bool ordered = false;
        uint64_t hostClass = 0;
        if (objc::windowsHostObjectClass(receiver, hostClass)) {
            std::string className;
            if (objc::windowsRuntimeClassName(hostClass, className)) {
                ordered = className.find("OrderedSet") != std::string::npos;
            }
        }
        const bool mutableCopy =
            selector == "mutableCopy" || selector == "mutableCopyWithZone:";
        const uint64_t copied = createSet(
            object.values, mutableCopy, ordered, object.countedSet);
        if (copied != 0 && object.countedSet) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(copied);
                found != state().objects.end()) {
                found->second.objectCounts = object.objectCounts;
            }
        }
        frame.generalPurpose[0] = copied;
        return core::Status::ok();
    }
    if (selector == "count") {
        frame.generalPurpose[0] = object.values.size();
        return core::Status::ok();
    }
    if (selector == "allObjects" || selector == "array") {
        frame.generalPurpose[0] = createArray(object.values);
        return core::Status::ok();
    }
    if (selector == "set") {
        frame.generalPurpose[0] = createSet(object.values, false, false);
        return core::Status::ok();
    }
    if (selector == "orderedSet") {
        frame.generalPurpose[0] = createSet(object.values, true, true);
        return core::Status::ok();
    }
    if (selector == "objectAtIndex:") {
        const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
        frame.generalPurpose[0] =
            index < object.values.size() ? object.values[index] : 0;
        return core::Status::ok();
    }
    if (selector == "firstObject") {
        frame.generalPurpose[0] =
            object.values.empty() ? 0 : object.values.front();
        return core::Status::ok();
    }
    if (selector == "lastObject") {
        frame.generalPurpose[0] =
            object.values.empty() ? 0 : object.values.back();
        return core::Status::ok();
    }
    if (selector == "indexOfObject:") {
        const uint64_t candidate = frame.generalPurpose[2];
        size_t index = 0;
        for (; index < object.values.size(); ++index) {
            if (foundationObjectsEqual(frame, object.values[index], candidate)) {
                break;
            }
        }
        frame.generalPurpose[0] =
            index < object.values.size() ? static_cast<uint64_t>(index)
                                         : kNSNotFound;
        return core::Status::ok();
    }
    if (selector == "anyObject") {
        frame.generalPurpose[0] = object.values.empty() ? 0 : object.values.front();
        return core::Status::ok();
    }
    if (selector == "containsObject:" || selector == "contains:") {
        const uint64_t candidate = frame.generalPurpose[2];
        bool found = false;
        for (const uint64_t value : object.values) {
            if (foundationObjectsEqual(frame, value, candidate)) {
                found = true;
                break;
            }
        }
        if (traceFoundationPlugin() && object.values.size() >= 100) {
            std::string candidateText;
            const bool readable = win32FoundationStringValue(frame, candidate, candidateText);
            ObjectKind candidateKind = ObjectKind::Generic;
            bool candidateTracked = false;
            std::string candidateStored;
            {
                std::lock_guard lock(state().mutex);
                if (const auto entry = state().objects.find(candidate);
                    entry != state().objects.end()) {
                    candidateKind = entry->second.kind;
                    candidateStored = entry->second.text;
                    candidateTracked = true;
                }
            }
            std::fprintf(stderr, "[MosaicPlugin] BIG set containsObject token=0x%llx readable=%d text='%s' kind=%d tracked=%d stored='%s' -> %d (size=%zu)\n",
                         static_cast<unsigned long long>(candidate), readable ? 1 : 0,
                         candidateText.c_str(), static_cast<int>(candidateKind),
                         candidateTracked ? 1 : 0, candidateStored.c_str(),
                         found ? 1 : 0, object.values.size());
        }
        if (traceFoundationPlugin() && object.values.size() <= 8) {
            std::string candidateText;
            if (win32FoundationStringValue(frame, candidate, candidateText) &&
                (candidateText.find("IDECanvas") != std::string::npos ||
                 candidateText.find("IDEFoundation") != std::string::npos ||
                 candidateText.find("com.apple.dt") != std::string::npos)) {
                std::fprintf(stderr, "[MosaicPlugin] set containsObject '%s' -> %d (size=%zu)",
                             candidateText.c_str(), found ? 1 : 0, object.values.size());
                for (const uint64_t value : object.values) {
                    std::string valueText;
                    if (!win32FoundationStringValue(frame, value, valueText)) {
                        valueText = "<non-string>";
                    }
                    std::fprintf(stderr, " [%s]", valueText.c_str());
                }
                std::fprintf(stderr, "\n");
            }
        } else if (traceFoundationPlugin()) {
            std::string candidateText;
            if (win32FoundationStringValue(frame, candidate, candidateText) &&
                (candidateText.find("IDECanvas") != std::string::npos ||
                 candidateText.find("IDEFoundation") != std::string::npos)) {
                std::fprintf(stderr, "[MosaicPlugin] set containsObject '%s' -> %d (size=%zu)\n",
                             candidateText.c_str(), found ? 1 : 0, object.values.size());
            }
        }
        frame.generalPurpose[0] = found ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "setByAddingObject:") {
        std::vector<uint64_t> values = object.values;
        const uint64_t candidate = frame.generalPurpose[2];
        bool present = false;
        for (const uint64_t value : values) {
            if (foundationObjectsEqual(frame, value, candidate)) {
                present = true;
                break;
            }
        }
        if (!present) values.push_back(candidate);
        frame.generalPurpose[0] = createSet(std::move(values));
        return core::Status::ok();
    }
    if (selector == "setByAddingObjectsFromArray:" ||
        selector == "setByAddingObjectsFromSet:" ||
        selector == "setByAddingObjectsFromOrderedSet:") {
        std::vector<uint64_t> additions;
        {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                (other->second.kind == ObjectKind::Array ||
                 other->second.kind == ObjectKind::Set)) {
                additions = other->second.values;
            }
        }
        std::vector<uint64_t> values = object.values;
        for (const uint64_t candidate : additions) {
            bool present = false;
            for (const uint64_t value : values) {
                if (foundationObjectsEqual(frame, value, candidate)) {
                    present = true;
                    break;
                }
            }
            if (!present) values.push_back(candidate);
        }
        bool ordered = false;
        uint64_t hostClass = 0;
        if (objc::windowsHostObjectClass(receiver, hostClass)) {
            std::string className;
            if (objc::windowsRuntimeClassName(hostClass, className)) {
                ordered = className.find("OrderedSet") != std::string::npos;
            }
        }
        frame.generalPurpose[0] =
            createSet(std::move(values), false, ordered);
        return core::Status::ok();
    }
    if (selector == "isSubsetOfSet:" || selector == "intersectsSet:") {
        std::vector<uint64_t> other;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                (found->second.kind == ObjectKind::Set ||
                 found->second.kind == ObjectKind::Array)) {
                other = found->second.values;
            }
        }
        if (selector == "isSubsetOfSet:") {
            bool subset = true;
            for (const uint64_t value : object.values) {
                bool present = false;
                for (const uint64_t candidate : other) {
                    if (foundationObjectsEqual(frame, value, candidate)) {
                        present = true;
                        break;
                    }
                }
                if (!present) { subset = false; break; }
            }
            frame.generalPurpose[0] = subset ? 1U : 0U;
        } else {
            bool intersects = false;
            for (const uint64_t value : object.values) {
                for (const uint64_t candidate : other) {
                    if (foundationObjectsEqual(frame, value, candidate)) {
                        intersects = true;
                        break;
                    }
                }
                if (intersects) break;
            }
            frame.generalPurpose[0] = intersects ? 1U : 0U;
        }
        return core::Status::ok();
    }
    if (selector == "member:") {
        const uint64_t candidate = frame.generalPurpose[2];
        uint64_t found = 0;
        for (const uint64_t value : object.values) {
            if (foundationObjectsEqual(frame, value, candidate)) {
                found = value;
                break;
            }
        }
        frame.generalPurpose[0] = found;
        return core::Status::ok();
    }
    if (selector == "isEqualToSet:" || selector == "isEqual:") {
        std::vector<uint64_t> other;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                (found->second.kind == ObjectKind::Set ||
                 found->second.kind == ObjectKind::Array)) {
                other = found->second.values;
            }
        }
        bool equal = other.size() == object.values.size();
        if (equal) {
            for (const uint64_t value : object.values) {
                bool matched = false;
                for (const uint64_t candidate : other) {
                    if (foundationObjectsEqual(frame, value, candidate)) {
                        matched = true;
                        break;
                    }
                }
                if (!matched) {
                    equal = false;
                    break;
                }
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "addObject:") {
        const uint64_t value = frame.generalPurpose[2];
        if (object.countedSet) {
            uint64_t matched = 0;
            bool present = false;
            for (const uint64_t existing : object.values) {
                if (existing == value ||
                    foundationObjectsEqual(frame, existing, value)) {
                    matched = existing;
                    present = true;
                    break;
                }
            }
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Set) {
                auto& payload = found->second;
                if (present) {
                    ++payload.objectCounts[matched];
                } else {
                    payload.values.push_back(value);
                    payload.objectCounts[value] = 1;
                }
            }
            return core::Status::ok();
        }
        bool present = false;
        for (const uint64_t existing : object.values) {
            if (existing == value ||
                foundationObjectsEqual(frame, existing, value)) {
                present = true;
                break;
            }
        }
        if (!present) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Set) {
                auto& values = found->second.values;
                bool stillAbsent = true;
                for (const uint64_t existing : values) {
                    if (existing == value) {
                        stillAbsent = false;
                        break;
                    }
                }
                if (stillAbsent) values.push_back(value);
            }
        }
        return core::Status::ok();
    }
    if (selector == "addObjectsFromArray:") {
        std::vector<uint64_t> additions;
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                (other->second.kind == ObjectKind::Array ||
                 other->second.kind == ObjectKind::Set)) {
                additions = other->second.values;
            }
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Set) {
                values = found->second.values;
            }
        }
        for (const uint64_t candidate : additions) {
            bool present = false;
            for (const uint64_t existing : values) {
                if (existing == candidate ||
                    foundationObjectsEqual(frame, existing, candidate)) {
                    present = true;
                    break;
                }
            }
            if (!present) values.push_back(candidate);
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Set) {
            found->second.values = std::move(values);
        }
        return core::Status::ok();
    }
    if (selector == "unionSet:") {
        std::vector<uint64_t> values = object.values;
        std::vector<uint64_t> additions;
        {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                (other->second.kind == ObjectKind::Set ||
                 other->second.kind == ObjectKind::Array)) {
                additions = other->second.values;
            }
        }
        for (const uint64_t candidate : additions) {
            bool present = false;
            for (const uint64_t existing : values) {
                if (existing == candidate ||
                    foundationObjectsEqual(frame, existing, candidate)) {
                    present = true;
                    break;
                }
            }
            if (!present) values.push_back(candidate);
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Set) {
            found->second.values = std::move(values);
        }
        return core::Status::ok();
    }
    if (selector == "intersectSet:") {
        std::vector<uint64_t> otherValues;
        {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                other->second.kind == ObjectKind::Set) {
                otherValues = other->second.values;
            } else {
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
        }
        std::vector<uint64_t> kept;
        for (const uint64_t value : object.values) {
            for (const uint64_t candidate : otherValues) {
                if (value == candidate ||
                    foundationObjectsEqual(frame, value, candidate)) {
                    kept.push_back(value);
                    break;
                }
            }
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Set) {
            found->second.values = std::move(kept);
        }
        return core::Status::ok();
    }
    if (selector == "removeObject:" && object.countedSet) {
        const uint64_t candidate = frame.generalPurpose[2];
        uint64_t matched = 0;
        bool foundMatch = false;
        for (const uint64_t existing : object.values) {
            if (existing == candidate ||
                foundationObjectsEqual(frame, existing, candidate)) {
                matched = existing;
                foundMatch = true;
                break;
            }
        }
        if (!foundMatch) return core::Status::ok();
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Set) {
            auto& payload = found->second;
            const auto count = payload.objectCounts.find(matched);
            if (count != payload.objectCounts.end() && count->second > 1) {
                --count->second;
            } else {
                payload.objectCounts.erase(matched);
                payload.values.erase(
                    std::remove(payload.values.begin(), payload.values.end(),
                                matched),
                    payload.values.end());
            }
        }
        return core::Status::ok();
    }
    if (selector == "removeObject:" || selector == "minusSet:" ||
        selector == "removeObjectsInArray:") {
        std::vector<uint64_t> removed;
        if (selector == "removeObject:") {
            removed.push_back(frame.generalPurpose[2]);
        } else {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                (other->second.kind == ObjectKind::Set ||
                 other->second.kind == ObjectKind::Array)) {
                removed = other->second.values;
            }
        }
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Set) {
                values = found->second.values;
            }
        }
        values.erase(std::remove_if(values.begin(), values.end(),
            [&](uint64_t value) {
                for (const uint64_t candidate : removed) {
                    if (foundationObjectsEqual(frame, value, candidate)) {
                        return true;
                    }
                }
                return false;
            }), values.end());
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Set) {
            found->second.values = std::move(values);
        }
        return core::Status::ok();
    }
    if (selector == "removeAllObjects") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Set) {
            found->second.values.clear();
            found->second.objectCounts.clear();
        }
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchDictionaryMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "initWithCapacity:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithContentsOfFile:" ||
        selector == "initWithContentsOfURL:" ||
        selector == "initWithContentsOfFile:options:error:" ||
        selector == "initWithContentsOfURL:options:error:") {
        const std::string path =
            foundationPathArgument(frame, frame.generalPurpose[2]);
        const uint64_t parsed = path.empty()
            ? 0 : readFoundationPlistObject(path, true);
        if (parsed == 0) {
            frame.generalPurpose[0] = 0;
            if (selector.ends_with("options:error:")) {
                std::error_code existsError;
                const bool exists = !path.empty() &&
                    std::filesystem::exists(
                        std::filesystem::path(
                            hostPathForFoundationPath(path)),
                        existsError);
                writeFoundationGuestErrorToken(
                    frame, frame.generalPurpose[4], exists ? 3840 : 260);
            }
            return core::Status::ok();
        }
        std::unordered_map<std::string, uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            if (const auto parsedEntry = state().objects.find(parsed);
                parsedEntry != state().objects.end() &&
                parsedEntry->second.kind == ObjectKind::Dictionary) {
                values = parsedEntry->second.keyedValues;
            }
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Dictionary) {
                found->second.keyedValues = std::move(values);
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithObjectsAndKeys:") {
        auto values = collectFoundationDictionaryPairs(frame);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Dictionary) {
            found->second.keyedValues = std::move(values);
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithObject:forKey:") {
        std::string key;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[3], key);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Dictionary) {
            if (key.empty()) found->second.keyedValues.clear();
            else found->second.keyedValues.insert_or_assign(
                std::move(key), frame.generalPurpose[2]);
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "countByEnumeratingWithState:objects:count:") {
        std::vector<uint64_t> keys;
        keys.reserve(object.keyedValues.size());
        for (const auto& [key, value] : object.keyedValues) {
            (void)value;
            const uint64_t keyString = createString(key);
            if (keyString != 0) keys.push_back(keyString);
        }
        return dispatchFastEnumeration(frame, keys);
    }
    if (selector == "initWithDictionary:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() &&
            other->second.kind == ObjectKind::Dictionary) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Dictionary) {
                found->second.keyedValues = other->second.keyedValues;
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
        frame.generalPurpose[0] = createDictionary(object.keyedValues, true);
        return core::Status::ok();
    }
    if (selector == "count") {
        frame.generalPurpose[0] = object.keyedValues.size();
        return core::Status::ok();
    }
    if (selector == "objectForKey:" || selector == "objectForKeyedSubscript:" ||
        selector == "valueForKey:") {
        std::string key;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2], key)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const auto found = object.keyedValues.find(key);
        frame.generalPurpose[0] = found == object.keyedValues.end() ? 0 : found->second;
        if (traceFoundationPlugin() && key == "CFBundleIdentifier") {
            std::fprintf(stderr, "[MosaicPlugin] dict CFBundleIdentifier receiver=0x%llx found=%d value=0x%llx\n",
                         static_cast<unsigned long long>(receiver),
                         found == object.keyedValues.end() ? 0 : 1,
                         static_cast<unsigned long long>(frame.generalPurpose[0]));
        }
        return core::Status::ok();
    }
    if (selector == "allKeys") {
        std::vector<uint64_t> keys;
        keys.reserve(object.keyedValues.size());
        for (const auto& [key, value] : object.keyedValues) {
            (void)value;
            const uint64_t string = createString(key);
            if (string == 0) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            keys.push_back(string);
        }
        frame.generalPurpose[0] = createArray(std::move(keys));
        return core::Status::ok();
    }
    if (selector == "allValues") {
        std::vector<uint64_t> values;
        values.reserve(object.keyedValues.size());
        for (const auto& [key, value] : object.keyedValues) {
            (void)key;
            values.push_back(value);
        }
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (selector == "keyEnumerator" || selector == "objectEnumerator") {
        std::vector<uint64_t> values;
        values.reserve(object.keyedValues.size());
        for (const auto& [key, value] : object.keyedValues) {
            if (selector == "keyEnumerator") {
                const uint64_t keyString = createString(key);
                if (keyString != 0) values.push_back(keyString);
            } else {
                values.push_back(value);
            }
        }
        frame.generalPurpose[0] = createEnumeratorObject(std::move(values));
        return core::Status::ok();
    }
    if (selector == "setObject:forKey:" || selector == "setValue:forKey:" ||
        selector == "setObject:forKeyedSubscript:") {
        std::string key;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[3], key)) {
            return core::Status::ok();
        }
        const uint64_t value = frame.generalPurpose[2];
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Dictionary) {
            if (value == 0) found->second.keyedValues.erase(key);
            else found->second.keyedValues.insert_or_assign(key, value);
        }
        return core::Status::ok();
    }
    if (selector == "removeObjectForKey:") {
        std::string key;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2], key)) {
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Dictionary) {
            found->second.keyedValues.erase(key);
        }
        return core::Status::ok();
    }
    if (selector == "removeObjectsForKeys:") {
        std::vector<uint64_t> keyTokens;
        {
            std::lock_guard lock(state().mutex);
            if (const auto array = state().objects.find(frame.generalPurpose[2]);
                array != state().objects.end() &&
                array->second.kind == ObjectKind::Array) {
                keyTokens = array->second.values;
            }
        }
        std::vector<std::string> keys;
        for (const uint64_t token : keyTokens) {
            std::string key;
            if (win32FoundationStringValue(frame, token, key)) {
                keys.push_back(std::move(key));
            }
        }
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Dictionary) {
            for (const auto& key : keys) found->second.keyedValues.erase(key);
        }
        return core::Status::ok();
    }
    if (selector == "enumerateKeysAndObjectsUsingBlock:") {
        const uint64_t block = frame.generalPurpose[2];
        if (block == 0) return core::Status::ok();
        uint64_t* stop = acquireEnumerationStop();
        if (stop == nullptr) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "NSDictionary enumeration nesting is too deep");
        }
        struct StopGuard {
            uint64_t* slot;
            ~StopGuard() { releaseEnumerationStop(slot); }
        } guard{stop};
        std::vector<std::pair<uint64_t, uint64_t>> entries;
        entries.reserve(object.keyedValues.size());
        for (const auto& [key, value] : object.keyedValues) {
            const uint64_t keyToken = createString(key);
            if (keyToken == 0) break;
            entries.emplace_back(keyToken, value);
        }
        for (const auto& [keyToken, valueToken] : entries) {
            std::array<uint64_t, 8> arguments{};
            arguments[0] = keyToken;
            arguments[1] = valueToken;
            arguments[2] = reinterpret_cast<uint64_t>(stop);
            uint64_t ignored = 0;
            const auto status = invokeFoundationGuestBlock(
                frame, block, arguments, 3, ignored);
            if (!status) return status;
            if (*stop != 0) break;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "removeAllObjects") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() && found->second.kind == ObjectKind::Dictionary) {
            found->second.keyedValues.clear();
        }
        return core::Status::ok();
    }
    if (selector == "addEntriesFromDictionary:" || selector == "setDictionary:") {
        std::lock_guard lock(state().mutex);
        const auto other = state().objects.find(frame.generalPurpose[2]);
        if (other != state().objects.end() && other->second.kind == ObjectKind::Dictionary) {
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() && found->second.kind == ObjectKind::Dictionary) {
                if (selector == "setDictionary:") found->second.keyedValues.clear();
                for (const auto& [key, value] : other->second.keyedValues) {
                    found->second.keyedValues.insert_or_assign(key, value);
                }
            }
        }
        return core::Status::ok();
    }
    if (selector == "enumerateKeysAndObjectsWithOptions:usingBlock:") {
        const uint64_t block = frame.generalPurpose[3];
        if (block == 0) return core::Status::ok();
        uint64_t* stop = acquireEnumerationStop();
        if (stop == nullptr) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "NSDictionary enumeration nesting is too deep");
        }
        struct StopGuard {
            uint64_t* slot;
            ~StopGuard() { releaseEnumerationStop(slot); }
        } guard{stop};
        std::vector<std::pair<uint64_t, uint64_t>> entries;
        entries.reserve(object.keyedValues.size());
        for (const auto& [key, value] : object.keyedValues) {
            entries.emplace_back(createString(key), value);
        }
        for (const auto& [keyToken, valueToken] : entries) {
            std::array<uint64_t, 8> arguments{};
            arguments[0] = keyToken;
            arguments[1] = valueToken;
            arguments[2] = reinterpret_cast<uint64_t>(stop);
            uint64_t ignored = 0;
            const auto status = invokeFoundationGuestBlock(
                frame, block, arguments, 3, ignored);
            if (!status) return status;
            if (*stop != 0) break;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "allKeysForObject:") {
        std::vector<uint64_t> keys;
        for (const auto& [key, value] : object.keyedValues) {
            if (foundationObjectsEqual(frame, value,
                                       frame.generalPurpose[2])) {
                keys.push_back(createString(key));
            }
        }
        frame.generalPurpose[0] = createArray(std::move(keys));
        return core::Status::ok();
    }
    if (selector == "objectsForKeys:notFoundMarker:") {
        std::vector<uint64_t> requested;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(frame.generalPurpose[2]);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Array) {
                requested = found->second.values;
            }
        }
        std::vector<uint64_t> values;
        values.reserve(requested.size());
        for (const uint64_t keyToken : requested) {
            std::string key;
            (void)win32FoundationStringValue(frame, keyToken, key);
            const auto found = object.keyedValues.find(key);
            values.push_back(found == object.keyedValues.end()
                                 ? frame.generalPurpose[3] : found->second);
        }
        frame.generalPurpose[0] = createArray(std::move(values));
        return core::Status::ok();
    }
    if (selector == "getObjects:andKeys:") {
        const uint64_t objectsPointer = frame.generalPurpose[2];
        const uint64_t keysPointer = frame.generalPurpose[3];
        const size_t count = object.keyedValues.size();
        if (count != 0 && objectsPointer != 0 && keysPointer != 0) {
            auto* objects = writableGuestBytes(
                frame, objectsPointer, count * sizeof(uint64_t));
            auto* keys = writableGuestBytes(
                frame, keysPointer, count * sizeof(uint64_t));
            if (objects != nullptr && keys != nullptr) {
                size_t index = 0;
                for (const auto& [key, value] : object.keyedValues) {
                    const uint64_t keyToken = createString(key);
                    std::memcpy(objects + index * sizeof(uint64_t), &value,
                                sizeof(value));
                    std::memcpy(keys + index * sizeof(uint64_t), &keyToken,
                                sizeof(keyToken));
                    ++index;
                }
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "keysSortedByValueUsingComparator:" ||
        selector == "keysSortedByValueUsingSelector:") {
        const uint64_t comparator = frame.generalPurpose[2];
        std::vector<std::pair<std::string, uint64_t>> entries(
            object.keyedValues.begin(), object.keyedValues.end());
        if (selector == "keysSortedByValueUsingComparator:" &&
            comparator != 0) {
            core::Status error = core::Status::ok();
            std::stable_sort(entries.begin(), entries.end(),
                [&](const auto& left, const auto& right) {
                    if (!error) {
                        std::array<uint64_t, 8> arguments{};
                        arguments[0] = left.second;
                        arguments[1] = right.second;
                        uint64_t raw = 0;
                        error = invokeFoundationGuestBlock(
                            frame, comparator, arguments, 2, raw);
                        if (error) return false;
                        return static_cast<int64_t>(raw) < 0;
                    }
                    return false;
                });
            if (!error) return error;
        } else if (selector == "keysSortedByValueUsingSelector:") {
            std::stable_sort(entries.begin(), entries.end(),
                [&](const auto& left, const auto& right) {
                    return foundationCompareObjects(
                        frame, left.second, right.second, comparator) < 0;
                });
        }
        std::vector<uint64_t> keys;
        keys.reserve(entries.size());
        for (const auto& [key, value] : entries) {
            (void)value;
            keys.push_back(createString(key));
        }
        frame.generalPurpose[0] = createArray(std::move(keys));
        return core::Status::ok();
    }
    if (selector == "description" || selector == "descriptionWithLocale:") {
        std::string text = "{";
        bool first = true;
        for (const auto& [key, value] : object.keyedValues) {
            if (!first) text += ", ";
            first = false;
            std::string valueText;
            (void)win32FoundationStringValue(frame, value, valueText);
            text += key + " = " + valueText + ";";
        }
        text += "}";
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    if (selector == "fileType" || selector == "fileTypeAttribute" ||
        selector == "fileSize" || selector == "fileSizeBytes" ||
        selector == "fileModificationDate" || selector == "fileCreationDate" ||
        selector == "filePosixPermissions" || selector == "fileOwnerAccountName" ||
        selector == "fileGroupOwnerAccountName" ||
        selector == "fileSystemNumber" || selector == "fileSystemFileNumber" ||
        selector == "fileExtensionHidden" || selector == "fileHFSCreatorCode" ||
        selector == "fileHFSTypeCode" || selector == "fileIsImmutable" ||
        selector == "fileIsAppendOnly" || selector == "fileSystem" ||
        selector == "fileSystemAttributes") {
        const char* key = "NSFileType";
        if (selector == "fileSize") key = "NSFileSize";
        else if (selector == "fileSizeBytes") key = "NSFileSize";
        else if (selector == "fileModificationDate")
            key = "NSFileModificationDate";
        else if (selector == "fileCreationDate") key = "NSFileCreationDate";
        else if (selector == "filePosixPermissions")
            key = "NSFilePosixPermissions";
        else if (selector == "fileOwnerAccountName")
            key = "NSFileOwnerAccountName";
        else if (selector == "fileGroupOwnerAccountName")
            key = "NSFileGroupOwnerAccountName";
        else if (selector == "fileSystemNumber")
            key = "NSFileSystemNumber";
        else if (selector == "fileSystemFileNumber")
            key = "NSFileSystemFileNumber";
        else if (selector == "fileExtensionHidden")
            key = "NSFileExtensionHidden";
        else if (selector == "fileHFSCreatorCode")
            key = "NSFileHFSCreatorCode";
        else if (selector == "fileHFSTypeCode") key = "NSFileHFSTypeCode";
        else if (selector == "fileIsImmutable") key = "NSFileImmutable";
        else if (selector == "fileIsAppendOnly") key = "NSFileAppendOnly";
        const auto found = object.keyedValues.find(key);
        frame.generalPurpose[0] =
            found == object.keyedValues.end() ? 0 : found->second;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchBundleMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "initWithPath:" || selector == "initWithURL:" ||
        selector == "initWithURL:allowUserInteraction:") {
        std::string path;
        if (selector == "initWithPath:") {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], path);
        } else {
            path = foundationObjectPath(frame.generalPurpose[2]);
        }
        path = normalizeFoundationPath(std::move(path));
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Bundle) {
                found->second.text = path;
            }
            if (!path.empty()) state().bundlesByPath[path] = receiver;
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "init" || selector == "description") {
        frame.generalPurpose[0] = selector == "description"
            ? createString("<NSBundle " + object.text + ">") : receiver;
        return core::Status::ok();
    }
    if (selector == "loadAndReturnError:" ||
        selector == "load" || selector == "unload") {
        // Xcode's DVTPlugInManager asks every plug-in bundle to load during
        // _IDEInitializePlugIns. Executing those binaries would require the
        // full plug-in import closure (tens of thousands of strong imports)
        // plus Objective-C exception unwinding. Keep bundles marked loaded as
        // before so startup reaches the welcome window; the Dependency Engine
        // must close the plug-in import audit before transparent loading is
        // enabled here.
        bool success = selector == "unload";
        if (selector == "unload") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.valid = false;
            }
        } else {
            success = true;
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.valid = true;
            }
        }
        if (selector == "loadAndReturnError:" &&
            frame.generalPurpose[2] != 0) {
            if (success) {
                uint64_t zero = 0;
                if (auto* out = writableGuestBytes(
                        frame, frame.generalPurpose[2], sizeof(zero));
                    out != nullptr) {
                    std::memcpy(out, &zero, sizeof(zero));
                }
            } else {
                writeFoundationGuestErrorToken(
                    frame, frame.generalPurpose[2], 256);
            }
        }
        frame.generalPurpose[0] = success ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "isLoaded") {
        frame.generalPurpose[0] = object.valid ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "bundlePath") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "bundleURL" || selector == "resourceURL" ||
        selector == "executableURL" || selector == "builtInPlugInsURL" ||
        selector == "privateFrameworksURL" || selector == "sharedFrameworksURL" ||
        selector == "sharedSupportURL") {
        std::filesystem::path path(hostPathForFoundationPath(object.text));
        if (selector == "resourceURL") {
            path = foundationBundleResourceDirectory(object.text);
        } else if (selector == "executableURL") {
            std::string executable;
            {
                std::lock_guard lock(state().mutex);
                if (object.text == state().bundlePath) executable = state().executablePath;
            }
            path = executable.empty()
                ? foundationBundleExecutablePath(object.text)
                : std::filesystem::path(hostPathForFoundationPath(executable));
        } else if (selector == "builtInPlugInsURL") {
            path = path / "Contents" / "PlugIns";
        } else if (selector == "privateFrameworksURL") {
            path = path / "Contents" / "Frameworks";
        } else if (selector == "sharedFrameworksURL") {
            path = path / "Contents" / "SharedFrameworks";
        } else if (selector == "sharedSupportURL") {
            path = path / "Contents" / "SharedSupport";
        }
        frame.generalPurpose[0] = createURLObject(path.generic_string());
        return core::Status::ok();
    }
    if (selector == "resourcePath") {
        const std::filesystem::path resources =
            foundationBundleResourceDirectory(object.text);
        frame.generalPurpose[0] =
            createString(normalizeFoundationPath(resources.generic_string()));
        return core::Status::ok();
    }
    if (selector == "builtInPlugInsPath" ||
        selector == "privateFrameworksPath" ||
        selector == "sharedFrameworksPath" ||
        selector == "sharedSupportPath") {
        std::filesystem::path path(hostPathForFoundationPath(object.text));
        if (selector == "builtInPlugInsPath") {
            path /= "Contents";
            path /= "PlugIns";
        } else if (selector == "privateFrameworksPath") {
            path /= "Contents";
            path /= "Frameworks";
        } else if (selector == "sharedFrameworksPath") {
            path /= "Contents";
            path /= "SharedFrameworks";
        } else {
            path /= "Contents";
            path /= "SharedSupport";
        }
        frame.generalPurpose[0] =
            createString(normalizeFoundationPath(path.generic_string()));
        return core::Status::ok();
    }
    if (selector == "executablePath") {
        std::string executable;
        {
            std::lock_guard lock(state().mutex);
            if (object.text == state().bundlePath) executable = state().executablePath;
        }
        if (executable.empty()) {
            executable = normalizeFoundationPath(
                foundationBundleExecutablePath(object.text).generic_string());
        }
        frame.generalPurpose[0] = createString(std::move(executable));
        return core::Status::ok();
    }
    if (selector == "bundleIdentifier") {
        std::string identifier;
        {
            std::lock_guard lock(state().mutex);
            if (object.text == state().bundlePath) identifier = state().bundleIdentifier;
        }
        if (identifier.empty()) {
            const std::filesystem::path candidate =
                foundationBundleInfoPlistPath(object.text);
            std::error_code error;
            if (std::filesystem::exists(candidate, error)) {
                const uint64_t token =
                    readFoundationPlistDictionaryValue(candidate.string(),
                                                       "CFBundleIdentifier");
                (void)win32FoundationStringValue(frame, token, identifier);
            }
        }
        frame.generalPurpose[0] = identifier.empty()
            ? 0 : createString(std::move(identifier));
        if (traceFoundationPlugin()) {
            std::fprintf(stderr, "[MosaicPlugin] NSBundle bundleIdentifier path=%s -> 0x%llx\n",
                         object.text.c_str(),
                         static_cast<unsigned long long>(frame.generalPurpose[0]));
        }
        return core::Status::ok();
    }
    if (selector == "infoDictionary" ||
        selector == "localizedInfoDictionary") {
        const std::filesystem::path candidate =
            foundationBundleInfoPlistPath(object.text);
        const uint64_t dictionary = readFoundationPlistObject(candidate.string(), true);
        frame.generalPurpose[0] = dictionary != 0 ? dictionary : createDictionary({});
        return core::Status::ok();
    }
    if (selector == "objectForInfoDictionaryKey:") {
        std::string key;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], key);
        const std::filesystem::path candidate =
            foundationBundleInfoPlistPath(object.text);
        frame.generalPurpose[0] =
            key.empty() ? 0 : readFoundationPlistDictionaryValue(candidate.string(), key);
        return core::Status::ok();
    }
    if (selector == "pathForResource:ofType:" ||
        selector == "pathForResource:ofType:inDirectory:") {
        std::string name;
        std::string type;
        std::string directory;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
        if (frame.generalPurpose[3] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[3], type);
        }
        if (selector == "pathForResource:ofType:inDirectory:" &&
            frame.generalPurpose[4] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[4], directory);
        }
        std::filesystem::path root(hostPathForFoundationPath(object.text));
        std::filesystem::path resources =
            foundationBundleResourceDirectory(object.text);
        std::error_code error;
        if (!directory.empty()) resources /= directory;
        std::string filename = name;
        if (!type.empty()) {
            if (type.front() == '.') filename += type;
            else filename += "." + type;
        }
        std::filesystem::path candidate = resources / filename;
        if (!name.empty() && !std::filesystem::exists(candidate, error)) {
            candidate = root / filename;
        }
        frame.generalPurpose[0] =
            (!name.empty() && std::filesystem::exists(candidate, error))
            ? createString(normalizeFoundationPath(candidate.generic_string())) : 0;
        if (traceFoundationPlugin()) {
            std::fprintf(stderr, "[MosaicPlugin] pathForResource bundle=%s name=%s type=%s -> %s (candidate=%s exists=%d)\n",
                         object.text.c_str(), name.c_str(), type.c_str(),
                         frame.generalPurpose[0] != 0 ? "FOUND" : "null",
                         candidate.generic_string().c_str(),
                         std::filesystem::exists(candidate, error) ? 1 : 0);
        }
        return core::Status::ok();
    }
    if (selector == "pathsForResourcesOfType:inDirectory:" ||
        selector == "URLsForResourcesWithExtension:subdirectory:") {
        std::string type;
        std::string directory;
        if (frame.generalPurpose[2] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], type);
        }
        if (frame.generalPurpose[3] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[3], directory);
        }
        while (!type.empty() && type.front() == '.') type.erase(0, 1);
        std::filesystem::path resources =
            foundationBundleResourceDirectory(object.text);
        std::error_code error;
        if (!directory.empty()) resources /= directory;
        std::vector<std::string> matches;
        {
            std::vector<std::filesystem::path> pending{resources};
            size_t visited = 0;
            while (!pending.empty() && visited++ < 20000) {
                const std::filesystem::path current = std::move(pending.back());
                pending.pop_back();
                error.clear();
                std::filesystem::directory_iterator iterator(current, error);
                if (error) continue;
                for (const auto end = std::filesystem::directory_iterator();
                     iterator != end; iterator.increment(error)) {
                    if (error) break;
                    const auto& entry = *iterator;
                    error.clear();
                    if (entry.is_directory(error)) {
                        pending.push_back(entry.path());
                        continue;
                    }
                    if (entry.is_regular_file(error)) {
                        const std::string filename =
                            entry.path().filename().string();
                        if (type.empty()) {
                            matches.push_back(
                                normalizeFoundationPath(entry.path().generic_string()));
                        } else {
                            const std::string suffix = "." + type;
                            if (filename.size() > suffix.size() &&
                                filename.compare(filename.size() - suffix.size(),
                                                suffix.size(), suffix) == 0) {
                                matches.push_back(
                                    normalizeFoundationPath(entry.path().generic_string()));
                            }
                        }
                    }
                }
            }
        }
        std::sort(matches.begin(), matches.end());
        std::vector<uint64_t> tokens;
        tokens.reserve(matches.size());
        for (const auto& match : matches) {
            const uint64_t token = selector == "URLsForResourcesWithExtension:subdirectory:"
                ? createURLObject(match) : createString(match);
            if (token != 0) tokens.push_back(token);
        }
        frame.generalPurpose[0] = createArray(std::move(tokens));
        return core::Status::ok();
    }
    if (selector == "localizedStringForKey:value:table:") {
        frame.generalPurpose[0] = frame.generalPurpose[3] != 0
            ? frame.generalPurpose[3] : frame.generalPurpose[2];
        return core::Status::ok();
    }
    if (selector == "URLForResource:withExtension:" ||
        selector == "URLForResource:withExtension:subdirectory:") {
        std::string name;
        std::string type;
        std::string directory;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
        if (frame.generalPurpose[3] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[3], type);
        }
        if (selector == "URLForResource:withExtension:subdirectory:" &&
            frame.generalPurpose[4] != 0) {
            (void)win32FoundationStringValue(frame, frame.generalPurpose[4], directory);
        }
        std::filesystem::path root(hostPathForFoundationPath(object.text));
        std::filesystem::path resources =
            foundationBundleResourceDirectory(object.text);
        std::error_code error;
        if (!directory.empty()) resources /= directory;
        std::string filename = name;
        if (!type.empty()) {
            if (type.front() == '.') filename += type;
            else filename += "." + type;
        }
        std::filesystem::path candidate = resources / filename;
        if (!name.empty() && !std::filesystem::exists(candidate, error)) {
            candidate = root / filename;
        }
        frame.generalPurpose[0] =
            (!name.empty() && std::filesystem::exists(candidate, error))
            ? createURLObject(candidate.generic_string()) : 0;
        if (traceFoundationPlugin()) {
            std::fprintf(stderr, "[MosaicPlugin] URLForResource bundle=%s name=%s type=%s -> %s (candidate=%s exists=%d)\n",
                         object.text.c_str(), name.c_str(), type.c_str(),
                         frame.generalPurpose[0] != 0 ? "FOUND" : "null",
                         candidate.generic_string().c_str(),
                         std::filesystem::exists(candidate, error) ? 1 : 0);
        }
        return core::Status::ok();
    }

    if (selector == "principalClass") {
        const std::filesystem::path candidate =
            foundationBundleInfoPlistPath(object.text);
        std::string className;
        if (const uint64_t nameToken =
                readFoundationPlistDictionaryValue(
                    candidate.string(), "NSPrincipalClass");
            nameToken != 0) {
            (void)win32FoundationStringValue(frame, nameToken, className);
        }
        void* cls = className.empty()
            ? nullptr : objc::nativeClass(className);
        frame.generalPurpose[0] =
            cls != nullptr ? reinterpret_cast<uint64_t>(cls) : 0;
        return core::Status::ok();
    }
    if (selector == "developmentRegion") {
        frame.generalPurpose[0] = createString("en");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchRegularExpressionMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = createRegularExpressionObject(
            object.text, object.regexOptions);
        return core::Status::ok();
    }
    if (selector == "pattern") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "options") {
        frame.generalPurpose[0] = object.regexOptions;
        return core::Status::ok();
    }
    if (selector == "firstMatchInString:options:range:" ||
        selector == "rangeOfFirstMatchInString:options:range:" ||
        selector == "numberOfMatchesInString:options:range:" ||
        selector == "matchesInString:options:range:" ||
        selector == "enumerateMatchesInString:options:range:usingBlock:") {
        std::string text;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2], text)) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "NSRegularExpression string argument is invalid");
        }
        const uint64_t rangeLocation = frame.generalPurpose[4];
        const uint64_t rangeLength = frame.generalPurpose[5];
        const auto regex =
            compileFoundationRegex(object.text, object.regexOptions);
        if (selector == "rangeOfFirstMatchInString:options:range:") {
            if (!regex.has_value()) {
                frame.generalPurpose[0] = kNSNotFound;
                frame.generalPurpose[1] = 0;
                return core::Status::ok();
            }
            const auto matches = collectFoundationRegexMatches(
                *regex, text, rangeLocation, rangeLength, 1);
            if (matches.empty() || matches.front().empty()) {
                frame.generalPurpose[0] = kNSNotFound;
                frame.generalPurpose[1] = 0;
            } else {
                frame.generalPurpose[0] = matches.front()[0].first;
                frame.generalPurpose[1] = matches.front()[0].second;
            }
            return core::Status::ok();
        }
        if (selector == "enumerateMatchesInString:options:range:usingBlock:") {
            const uint64_t block = frame.generalPurpose[6];
            if (!regex.has_value() || block == 0) {
                return core::Status::ok();
            }
            const auto matches = collectFoundationRegexMatches(
                *regex, text, rangeLocation, rangeLength, 1U << 20);
            for (size_t index = 0; index < matches.size(); ++index) {
                const uint64_t result =
                    createTextCheckingResultObject(matches[index]);
                uint64_t stopFlag = 0;
                // The guest block receives (result, flags, BOOL *stop).
                std::array<uint64_t, 8> userArguments{};
                userArguments[0] = result;
                userArguments[1] = 0;
                userArguments[2] = 0;
                uint64_t ignored = 0;
                (void)invokeFoundationGuestBlock(
                    frame, block, userArguments, 3, ignored);
                (void)stopFlag;
            }
            return core::Status::ok();
        }
        if (!regex.has_value()) {
            if (selector == "firstMatchInString:options:range:") {
                frame.generalPurpose[0] = 0;
            } else if (selector == "matchesInString:options:range:") {
                frame.generalPurpose[0] = createArray({});
            } else {
                frame.generalPurpose[0] = 0;
            }
            return core::Status::ok();
        }
        if (selector == "firstMatchInString:options:range:") {
            const auto matches = collectFoundationRegexMatches(
                *regex, text, rangeLocation, rangeLength, 1);
            frame.generalPurpose[0] = matches.empty()
                ? 0 : createTextCheckingResultObject(matches.front());
            return core::Status::ok();
        }
        if (selector == "numberOfMatchesInString:options:range:") {
            const auto matches = collectFoundationRegexMatches(
                *regex, text, rangeLocation, rangeLength, 1U << 20);
            frame.generalPurpose[0] = static_cast<uint64_t>(matches.size());
            return core::Status::ok();
        }
        // matchesInString:options:range:
        const auto matches = collectFoundationRegexMatches(
            *regex, text, rangeLocation, rangeLength, 1U << 20);
        std::vector<uint64_t> resultObjects;
        resultObjects.reserve(matches.size());
        for (const auto& ranges : matches) {
            const uint64_t result = createTextCheckingResultObject(ranges);
            if (result != 0) resultObjects.push_back(result);
        }
        frame.generalPurpose[0] = createArray(std::move(resultObjects));
        return core::Status::ok();
    }
    if (selector == "stringByReplacingMatchesInString:options:range:withTemplate:") {
        std::string text;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2], text)) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "NSRegularExpression string argument is invalid");
        }
        std::string replacement;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[6],
                                         replacement);
        const uint64_t rangeLocation = frame.generalPurpose[4];
        const uint64_t rangeLength = frame.generalPurpose[5];
        const auto regex =
            compileFoundationRegex(object.text, object.regexOptions);
        if (!regex.has_value()) {
            frame.generalPurpose[0] = createString(text);
            return core::Status::ok();
        }
        size_t rangeStartByte = 0;
        size_t rangeEndByte = 0;
        if (!foundationRegexRangeBytes(text, rangeLocation, rangeLength,
                                       rangeStartByte, rangeEndByte)) {
            frame.generalPurpose[0] = createString(text);
            return core::Status::ok();
        }
        const auto matches = collectFoundationRegexMatches(
            *regex, text, rangeLocation, rangeLength, 1U << 20);
        std::string result;
        result.reserve(text.size());
        size_t cursor = rangeStartByte;
        for (const auto& ranges : matches) {
            if (ranges.empty()) continue;
            const auto full = ranges[0];
            if (full.first == kNSNotFound) continue;
            size_t matchStart = 0;
            size_t matchEnd = 0;
            if (!foundationRegexRangeBytes(text, full.first, full.second,
                                           matchStart, matchEnd)) {
                continue;
            }
            if (matchStart < cursor || matchEnd < matchStart ||
                matchEnd > rangeEndByte) {
                continue;
            }
            result.append(text, cursor, matchStart - cursor);
            for (size_t index = 0; index < replacement.size(); ++index) {
                const char ch = replacement[index];
                if (ch == '\\' && index + 1 < replacement.size()) {
                    result.push_back(replacement[++index]);
                    continue;
                }
                if (ch == '$' && index + 1 < replacement.size()) {
                    size_t next = index + 1;
                    size_t group = 0;
                    bool anyDigits = false;
                    while (next < replacement.size() &&
                           replacement[next] >= '0' &&
                           replacement[next] <= '9') {
                        group = group * 10 +
                            static_cast<size_t>(replacement[next] - '0');
                        anyDigits = true;
                        ++next;
                    }
                    if (anyDigits) {
                        if (group < ranges.size() &&
                            ranges[group].first != kNSNotFound) {
                            size_t groupStart = 0;
                            size_t groupEnd = 0;
                            if (foundationRegexRangeBytes(
                                    text, ranges[group].first,
                                    ranges[group].second, groupStart,
                                    groupEnd) &&
                                groupEnd >= groupStart &&
                                groupEnd <= text.size()) {
                                result.append(text, groupStart,
                                              groupEnd - groupStart);
                            }
                        }
                        index = next - 1;
                        continue;
                    }
                }
                result.push_back(ch);
            }
            cursor = matchEnd;
        }
        if (cursor < rangeEndByte) {
            result.append(text, cursor, rangeEndByte - cursor);
        }
        frame.generalPurpose[0] = createString(std::move(result));
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] =
            createString("<NSRegularExpression pattern=" + object.text + ">");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchTextCheckingResultMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "numberOfRanges") {
        frame.generalPurpose[0] =
            static_cast<uint64_t>(object.matchRanges.size());
        return core::Status::ok();
    }
    if (selector == "rangeAtIndex:" || selector == "rangeAt:") {
        const uint64_t index = frame.generalPurpose[2];
        if (index < object.matchRanges.size()) {
            frame.generalPurpose[0] = object.matchRanges[index].first;
            frame.generalPurpose[1] = object.matchRanges[index].second;
        } else {
            frame.generalPurpose[0] = kNSNotFound;
            frame.generalPurpose[1] = 0;
        }
        return core::Status::ok();
    }
    if (selector == "range") {
        if (object.matchRanges.empty()) {
            frame.generalPurpose[0] = kNSNotFound;
            frame.generalPurpose[1] = 0;
        } else {
            frame.generalPurpose[0] = object.matchRanges[0].first;
            frame.generalPurpose[1] = object.matchRanges[0].second;
        }
        return core::Status::ok();
    }
    if (selector == "resultType") {
        // NSTextCheckingTypeRegularExpression
        frame.generalPurpose[0] = 1ULL << 10;
        return core::Status::ok();
    }
    if (selector == "isEqual:") {
        bool equal = receiver == frame.generalPurpose[2];
        if (!equal) {
            std::lock_guard lock(state().mutex);
            const auto other = state().objects.find(frame.generalPurpose[2]);
            if (other != state().objects.end() &&
                other->second.kind == ObjectKind::TextCheckingResult) {
                equal = other->second.matchRanges == object.matchRanges;
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchEnumeratorMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "retain" ||
        selector == "autorelease" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "description") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "allObjects") {
        frame.generalPurpose[0] = createArray(object.values);
        return core::Status::ok();
    }
    if (selector == "count") {
        frame.generalPurpose[0] =
            static_cast<uint64_t>(object.values.size());
        return core::Status::ok();
    }
    if (selector == "nextObject") {
        uint64_t value = 0;
        {
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(receiver);
            if (found != state().objects.end() &&
                found->second.kind == ObjectKind::Enumerator) {
                const int64_t index = found->second.integerValue;
                if (index >= 0 &&
                    static_cast<size_t>(index) < found->second.values.size()) {
                    value = found->second.values[static_cast<size_t>(index)];
                    found->second.integerValue = index + 1;
                }
            }
        }
        frame.generalPurpose[0] = value;
        return core::Status::ok();
    }
    if (selector == "countByEnumeratingWithState:objects:count:") {
        return dispatchFastEnumeration(frame, object.values);
    }
    if (selector == "enumerateObjectsUsingBlock:") {
        const uint64_t block = frame.generalPurpose[2];
        if (block == 0) return core::Status::ok();
        uint64_t* stop = acquireEnumerationStop();
        if (stop == nullptr) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "NSEnumerator enumeration nesting is too deep");
        }
        struct StopGuard {
            uint64_t* slot;
            ~StopGuard() { releaseEnumerationStop(slot); }
        } guard{stop};
        for (size_t index = 0; index < object.values.size(); ++index) {
            uint64_t ignored = 0;
            const std::array<uint64_t, 8> userArguments{
                object.values[index], static_cast<uint64_t>(index), *stop};
            const auto status = invokeFoundationGuestBlock(
                frame, block, userArguments, 3, ignored);
            if (!status) return status;
            if (*stop != 0) break;
        }
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchValueMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "pointerValue" || selector == "nonretainedObjectValue" ||
        selector == "unretainedObjectValue") {
        frame.generalPurpose[0] = object.pointerValue;
        return core::Status::ok();
    }
    if (selector == "rangeValue") {
        if (object.valueBytes.size() >= 2 * sizeof(uint64_t)) {
            uint64_t location = 0;
            uint64_t length = 0;
            std::memcpy(&location, object.valueBytes.data(), sizeof(location));
            std::memcpy(&length, object.valueBytes.data() + sizeof(location),
                        sizeof(length));
            frame.generalPurpose[0] = location;
            frame.generalPurpose[1] = length;
        } else {
            frame.generalPurpose[0] = 0;
            frame.generalPurpose[1] = 0;
        }
        return core::Status::ok();
    }
    if (selector == "getValue:") {
        std::string bytes = object.valueBytes;
        if (bytes.empty()) {
            bytes.resize(sizeof(object.pointerValue));
            std::memcpy(bytes.data(), &object.pointerValue,
                        sizeof(object.pointerValue));
        }
        auto* destination = writableGuestBytes(
            frame, frame.generalPurpose[2], bytes.size());
        if (destination == nullptr) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "NSValue getValue: destination is unmapped");
        }
        std::memcpy(destination, bytes.data(), bytes.size());
        return core::Status::ok();
    }
    if (selector == "getValue:size:") {
        std::string bytes = object.valueBytes;
        if (bytes.empty()) {
            bytes.resize(sizeof(object.pointerValue));
            std::memcpy(bytes.data(), &object.pointerValue,
                        sizeof(object.pointerValue));
        }
        size_t count = static_cast<size_t>(frame.generalPurpose[3]);
        if (count > bytes.size()) count = bytes.size();
        if (count == 0) return core::Status::ok();
        auto* destination = writableGuestBytes(
            frame, frame.generalPurpose[2], count);
        if (destination == nullptr) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "NSValue getValue:size: destination is unmapped");
        }
        std::memcpy(destination, bytes.data(), count);
        return core::Status::ok();
    }
    if (selector == "pointValue" || selector == "CGPointValue" ||
        selector == "sizeValue" || selector == "CGSizeValue" ||
        selector == "rectValue" || selector == "CGRectValue") {
        const bool rect = selector == "rectValue" ||
                          selector == "CGRectValue";
        const size_t count = rect ? 4 : 2;
        const size_t needed = count * sizeof(double);
        double values[4] = {0.0, 0.0, 0.0, 0.0};
        if (object.valueBytes.size() >= needed) {
            std::memcpy(values, object.valueBytes.data(), needed);
        }
        for (size_t index = 0; index < count; ++index) {
            setLaneDouble(frame, index, values[index]);
        }
        return core::Status::ok();
    }
    if (selector == "objCType") {
        std::string type = object.valueType.empty() ? "^v" : object.valueType;
        frame.generalPurpose[0] = createString(std::move(type));
        return core::Status::ok();
    }
    if (selector == "isEqual:") {
        bool equal = receiver == frame.generalPurpose[2];
        if (!equal) {
            std::lock_guard lock(state().mutex);
            const auto other = state().objects.find(frame.generalPurpose[2]);
            if (other != state().objects.end() &&
                other->second.kind == ObjectKind::Value) {
                const auto& otherPayload = other->second;
                equal = otherPayload.valueType == object.valueType &&
                        otherPayload.valueBytes == object.valueBytes &&
                        otherPayload.pointerValue == object.pointerValue;
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "description") {
        char buffer[96]{};
        std::snprintf(buffer, sizeof(buffer), "<NSValue pointer=%#llx>",
                      static_cast<unsigned long long>(object.pointerValue));
        frame.generalPurpose[0] = createString(buffer);
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchNumberMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" || selector == "copyWithZone:" ||
        selector == "retain" || selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithBool:") {
        const std::string text = frame.generalPurpose[2] != 0 ? "1" : "0";
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = text;
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithInt:" || selector == "initWithInteger:" ||
        selector == "initWithLong:" || selector == "initWithLongLong:" ||
        selector == "initWithShort:" || selector == "initWithChar:" ||
        selector == "initWithUnsignedInt:" ||
        selector == "initWithUnsignedInteger:" ||
        selector == "initWithUnsignedLong:" ||
        selector == "initWithUnsignedLongLong:" ||
        selector == "initWithUnsignedShort:" ||
        selector == "initWithUnsignedChar:") {
        const bool isUnsigned =
            selector.find("Unsigned") != std::string_view::npos;
        std::string text = isUnsigned
            ? std::to_string(static_cast<uint64_t>(frame.generalPurpose[2]))
            : std::to_string(static_cast<int64_t>(frame.generalPurpose[2]));
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(text);
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithDouble:" || selector == "initWithFloat:") {
        double value = 0.0;
        std::memcpy(&value, &frame.vectors[0][0], sizeof(double));
        if (selector == "initWithFloat:") {
            value = static_cast<float>(value);
        }
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::to_string(value);
            }
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "boolValue") {
        const bool truthy = object.text == "1" || object.text == "true" ||
            object.text == "YES" ||
            std::strtod(object.text.c_str(), nullptr) != 0.0;
        frame.generalPurpose[0] = truthy ? 1 : 0;
        return core::Status::ok();
    }
    if (selector == "integerValue" || selector == "intValue" ||
        selector == "longValue" || selector == "longLongValue" ||
        selector == "shortValue" || selector == "charValue" ||
        selector == "unsignedIntegerValue" ||
        selector == "unsignedIntValue" || selector == "unsignedLongValue" ||
        selector == "unsignedLongLongValue") {
        if (object.text == "1" || object.text == "0") {
            frame.generalPurpose[0] = object.text == "1" ? 1U : 0U;
        } else {
            const double number = std::strtod(object.text.c_str(), nullptr);
            frame.generalPurpose[0] = static_cast<uint64_t>(
                static_cast<int64_t>(number));
        }
        return core::Status::ok();
    }
    if (selector == "doubleValue" || selector == "floatValue") {
        double value = std::strtod(object.text.c_str(), nullptr);
        if (selector == "floatValue") value = static_cast<float>(value);
        std::memcpy(&frame.vectors[0][0], &value, sizeof(double));
        return core::Status::ok();
    }
    if (selector == "stringValue" || selector == "description") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "isEqual:" || selector == "isEqualToNumber:") {
        std::string other;
        const uint64_t otherToken = frame.generalPurpose[2];
        bool equal = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(otherToken);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Number) {
                other = found->second.text;
                equal = other == object.text ||
                    std::strtod(other.c_str(), nullptr) ==
                        std::strtod(object.text.c_str(), nullptr);
            }
        }
        frame.generalPurpose[0] = equal ? 1 : 0;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchDateMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    constexpr double kReferenceDateUnix = 978307200.0;
    const auto readVector = [&frame]() {
        double value = 0.0;
        std::memcpy(&value, &frame.vectors[0][0], sizeof(value));
        return value;
    };
    const auto writeVector = [&frame](double value) {
        std::memcpy(&frame.vectors[0][0], &value, sizeof(value));
        frame.vectors[0][1] = 0;
    };
    const auto otherDateValue = [&](uint64_t otherToken, double& out) {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(otherToken);
        if (found == state().objects.end() ||
            found->second.kind != ObjectKind::Date) return false;
        out = found->second.scalarValue;
        return true;
    };
    const auto setDateValue = [&](double value) {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Date) {
            found->second.scalarValue = value;
        }
    };
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithTimeIntervalSince1970:") {
        setDateValue(readVector());
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithTimeIntervalSinceReferenceDate:") {
        setDateValue(kReferenceDateUnix + readVector());
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithTimeIntervalSinceNow:") {
        setDateValue(currentUnixTimeSeconds() + readVector());
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "copy" || selector == "copyWithZone:" ||
        selector == "retain" || selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "timeIntervalSince1970") {
        writeVector(object.scalarValue);
        return core::Status::ok();
    }
    if (selector == "timeIntervalSinceReferenceDate") {
        writeVector(object.scalarValue - kReferenceDateUnix);
        return core::Status::ok();
    }
    if (selector == "timeIntervalSinceNow") {
        writeVector(object.scalarValue - currentUnixTimeSeconds());
        return core::Status::ok();
    }
    if (selector == "timeIntervalSinceDate:") {
        double other = currentUnixTimeSeconds();
        if (otherDateValue(frame.generalPurpose[2], other)) {
            writeVector(object.scalarValue - other);
        } else {
            writeVector(0.0);
        }
        return core::Status::ok();
    }
    if (selector == "compare:" || selector == "isEqualToDate:" ||
        selector == "isEqual:") {
        double other = 0.0;
        const bool valid = otherDateValue(frame.generalPurpose[2], other);
        if (selector == "compare:") {
            int64_t comparison = 0;
            if (valid) {
                comparison = object.scalarValue < other ? -1
                           : object.scalarValue > other ? 1 : 0;
            }
            frame.generalPurpose[0] = static_cast<uint64_t>(comparison);
        } else {
            frame.generalPurpose[0] = valid && object.scalarValue == other ? 1U : 0U;
        }
        return core::Status::ok();
    }
    if (selector == "earlierDate:" || selector == "laterDate:") {
        double other = 0.0;
        if (!otherDateValue(frame.generalPurpose[2], other)) {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        const bool chooseOther = selector == "earlierDate:"
            ? other < object.scalarValue
            : other > object.scalarValue;
        frame.generalPurpose[0] = chooseOther ? frame.generalPurpose[2] : receiver;
        return core::Status::ok();
    }
    if (selector == "dateByAddingTimeInterval:" ||
        selector == "addTimeInterval:") {
        frame.generalPurpose[0] =
            createDateObject(object.scalarValue + readVector());
        return core::Status::ok();
    }
    if (selector == "initWithTimeInterval:sinceDate:") {
        double base = currentUnixTimeSeconds();
        (void)otherDateValue(frame.generalPurpose[2], base);
        setDateValue(base + readVector());
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "description") {
        char buffer[64]{};
        std::snprintf(buffer, sizeof(buffer), "%.6f", object.scalarValue);
        frame.generalPurpose[0] = createString(buffer);
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchTimerMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "fire") {
        return fireTimerToken(frame, receiver);
    }
    if (selector == "invalidate") {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::Timer) {
            found->second.valid = false;
            auto& timers = state().runLoopTimers;
            timers.erase(std::remove(timers.begin(), timers.end(), receiver),
                         timers.end());
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "isValid") {
        frame.generalPurpose[0] = object.valid ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "fireDate") {
        frame.generalPurpose[0] = createDateObject(object.fireDate);
        return core::Status::ok();
    }
    if (selector == "setFireDate:") {
        double date = 0.0;
        bool foundDate = false;
        {
            std::lock_guard lock(state().mutex);
            const auto dateEntry = state().objects.find(frame.generalPurpose[2]);
            if (dateEntry != state().objects.end() &&
                dateEntry->second.kind == ObjectKind::Date) {
                date = dateEntry->second.scalarValue;
                foundDate = true;
            }
        }
        if (foundDate) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::Timer) {
                found->second.fireDate = date;
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "timeInterval") {
        setLaneDouble(frame, 0, object.timeInterval);
        return core::Status::ok();
    }
    if (selector == "userInfo") {
        frame.generalPurpose[0] = object.userInfoToken;
        return core::Status::ok();
    }
    if (selector == "tolerance") {
        setLaneDouble(frame, 0, 0.0);
        return core::Status::ok();
    }
    if (selector == "setTolerance:") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] = createString(
            "<NSTimer interval=" + std::to_string(object.timeInterval) + ">");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchRunLoopMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    (void)object;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "addTimer:forMode:") {
        const uint64_t timer = frame.generalPurpose[2];
        if (timer != 0) {
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(timer);
            if (found != state().objects.end() &&
                found->second.kind == ObjectKind::Timer) {
                auto& timers = state().runLoopTimers;
                if (std::find(timers.begin(), timers.end(), timer) ==
                    timers.end()) {
                    timers.push_back(timer);
                }
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    const auto collectDueTimers = [&](double now, double* earliest) {
        std::vector<uint64_t> due;
        std::lock_guard lock(state().mutex);
        for (const uint64_t token : state().runLoopTimers) {
            const auto found = state().objects.find(token);
            if (found == state().objects.end() ||
                found->second.kind != ObjectKind::Timer ||
                !found->second.valid) {
                continue;
            }
            if (found->second.fireDate <= now) {
                due.push_back(token);
            } else if (earliest != nullptr) {
                *earliest = (std::min)(*earliest, found->second.fireDate);
            }
        }
        return due;
    };
    const auto deadlineForDate = [&](uint64_t dateToken, double& deadline) {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(dateToken);
        if (found == state().objects.end() ||
            found->second.kind != ObjectKind::Date) {
            return false;
        }
        deadline = found->second.scalarValue;
        return true;
    };
    if (selector == "runMode:beforeDate:") {
        double deadline = 0.0;
        if (!deadlineForDate(frame.generalPurpose[3], deadline)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const double now = currentUnixTimeSeconds();
        const auto due = collectDueTimers(now, nullptr);
        for (const uint64_t token : due) {
            const auto status = fireTimerToken(frame, token);
            if (!status) return status;
        }
        frame.generalPurpose[0] = due.empty() ? 0U : 1U;
        return core::Status::ok();
    }
    if (selector == "runUntilDate:") {
        double deadline = 0.0;
        if (!deadlineForDate(frame.generalPurpose[2], deadline)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const double now = currentUnixTimeSeconds();
        if (deadline <= now) {
            const auto due = collectDueTimers(now, nullptr);
            for (const uint64_t token : due) {
                const auto status = fireTimerToken(frame, token);
                if (!status) return status;
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        size_t iterations = 0;
        while (iterations++ < 10000) {
            const double current = currentUnixTimeSeconds();
            if (current >= deadline) break;
            double earliest = std::numeric_limits<double>::infinity();
            const auto due = collectDueTimers(current, &earliest);
            if (due.empty()) {
                if (!std::isfinite(earliest)) break;
                const double waitSeconds = (std::min)(
                    (std::min)((std::max)(0.0, earliest - current),
                               (std::max)(0.0, deadline - current)),
                    0.01);
                if (waitSeconds <= 0.0) break;
                std::this_thread::sleep_for(
                    std::chrono::duration<double>(waitSeconds));
                continue;
            }
            for (const uint64_t token : due) {
                const auto status = fireTimerToken(frame, token);
                if (!status) return status;
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "run") {
        const double now = currentUnixTimeSeconds();
        const auto due = collectDueTimers(now, nullptr);
        for (const uint64_t token : due) {
            const auto status = fireTimerToken(frame, token);
            if (!status) return status;
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "getCFRunLoop") {
        frame.generalPurpose[0] = win32CoreFoundationRunLoopToken();
        return core::Status::ok();
    }
    if (selector == "currentMode") {
        frame.generalPurpose[0] =
            createString("kCFRunLoopDefaultMode");
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] = createString("<NSRunLoop>");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchLocaleMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithLocaleIdentifier:") {
        std::string identifier;
        if (frame.generalPurpose[2] != 0) {
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[2], identifier);
        }
        identifier = normalizeLocaleIdentifier(std::move(identifier));
        {
            std::lock_guard lock(state().mutex);
            auto& payload = state().objects[receiver];
            payload.kind = ObjectKind::Locale;
            payload.text = std::move(identifier);
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "localeIdentifier" || selector == "description") {
        frame.generalPurpose[0] = createString(
            object.text.empty() ? "en_US" : object.text);
        return core::Status::ok();
    }
    if (selector == "preferredLanguages") {
        const uint64_t language = createString("en-US");
        frame.generalPurpose[0] =
            language != 0 ? createArray({language}) : 0;
        return core::Status::ok();
    }
    if (selector == "displayNameForKey:value:") {
        std::string value;
        if (win32FoundationStringValue(frame, frame.generalPurpose[3],
                                       value)) {
            frame.generalPurpose[0] = createString(std::move(value));
        } else {
            frame.generalPurpose[0] = 0;
        }
        return core::Status::ok();
    }
    if (selector == "objectForKey:") {
        std::string key;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2], key)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const std::string identifier =
            object.text.empty() ? "en_US" : object.text;
        std::string language;
        std::string script;
        std::string region;
        std::string variant;
        size_t start = 0;
        size_t componentIndex = 0;
        while (start <= identifier.size()) {
            const size_t separator = identifier.find('_', start);
            const size_t end = separator == std::string::npos
                ? identifier.size() : separator;
            const std::string component = identifier.substr(start, end - start);
            if (!component.empty()) {
                if (componentIndex == 0) language = component;
                else if (component.size() == 4 && script.empty())
                    script = component;
                else if (component.size() == 2 && region.empty())
                    region = component;
                else if (variant.empty()) variant = component;
                ++componentIndex;
            }
            if (separator == std::string::npos) break;
            start = separator + 1;
        }
        const auto keyIs = [&](std::initializer_list<std::string_view> names) {
            for (const auto name : names) {
                if (std::string_view(key) == name) return true;
            }
            return false;
        };
        uint64_t token = 0;
        if (keyIs({"NSLocaleIdentifier", "kCFLocaleIdentifierKey",
                   "identifier", "localeIdentifier"})) {
            token = createString(identifier);
        } else if (keyIs({"NSLocaleLanguageCode", "kCFLocaleLanguageCodeKey",
                          "language"})) {
            token = createString(language.empty() ? "en" : language);
        } else if (keyIs({"NSLocaleCountryCode", "kCFLocaleCountryCodeKey",
                          "country"})) {
            token = createString(region.empty() ? "US" : region);
        } else if (keyIs({"NSLocaleScriptCode", "kCFLocaleScriptCodeKey",
                          "script"})) {
            token = createString(script);
        } else if (keyIs({"NSLocaleVariantCode", "kCFLocaleVariantCodeKey",
                          "variant"})) {
            token = createString(variant);
        } else if (keyIs({"NSLocaleCurrencyCode", "currency"})) {
            token = createString("USD");
        } else if (keyIs({"NSLocaleCurrencySymbol"})) {
            token = createString("$");
        } else if (keyIs({"NSLocaleDecimalSeparator"})) {
            token = createString(".");
        } else if (keyIs({"NSLocaleGroupingSeparator"})) {
            token = createString(",");
        } else if (keyIs({"NSLocaleUsesMetricSystem"})) {
            token = createNumberObject("0");
        } else if (keyIs({"NSLocaleQuotationBeginDelimiterKey",
                          "NSLocaleQuotationEndDelimiterKey"})) {
            token = createString("\"");
        } else if (keyIs({"NSLocaleAlternateQuotationBeginDelimiterKey",
                          "NSLocaleAlternateQuotationEndDelimiterKey"})) {
            token = createString("'");
        } else if (keyIs({"NSLocaleCalendar"})) {
            std::unordered_map<std::string, uint64_t> calendar;
            calendar.emplace("NSCalendarIdentifier", createString("gregorian"));
            token = createDictionary(std::move(calendar));
        }
        frame.generalPurpose[0] = token;
        return core::Status::ok();
    }
    if (selector == "hash") {
        frame.generalPurpose[0] = std::hash<std::string>{}(object.text);
        return core::Status::ok();
    }
    if (selector == "isEqual:") {
        bool equal = receiver == frame.generalPurpose[2];
        if (!equal) {
            std::lock_guard lock(state().mutex);
            const auto other = state().objects.find(frame.generalPurpose[2]);
            if (other != state().objects.end() &&
                other->second.kind == ObjectKind::Locale) {
                equal = other->second.text == object.text;
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchDateFormatterMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    const bool isIso = object.kind == ObjectKind::ISO8601DateFormatter;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    const auto dateSeconds = [&](uint64_t token, double& out) {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(token);
        if (found == state().objects.end() ||
            found->second.kind != ObjectKind::Date) {
            return false;
        }
        out = found->second.scalarValue;
        return true;
    };
    if (selector == "dateFormat") {
        frame.generalPurpose[0] = createString(object.text);
        return core::Status::ok();
    }
    if (selector == "setDateFormat:") {
        std::string pattern;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2],
                                         pattern);
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end()) {
            found->second.text = std::move(pattern);
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "stringFromDate:") {
        double unixSeconds = 0.0;
        if (!dateSeconds(frame.generalPurpose[2], unixSeconds)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::string formatted;
        if (isIso) {
            const uint64_t options =
                static_cast<uint64_t>(object.integerValue);
            if ((options & (1U << 8)) != 0) {
                formatted = formatDateWithPattern(
                    unixSeconds, "yyyy-MM-dd'T'HH:mm:ss.SSS'Z'");
            } else {
                formatted = formatIso8601DateSeconds(unixSeconds);
            }
        } else {
            formatted = formatDateWithPattern(unixSeconds, object.text);
        }
        frame.generalPurpose[0] = createString(std::move(formatted));
        return core::Status::ok();
    }
    if (selector == "dateFromString:") {
        std::string text;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2],
                                        text)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        double unixSeconds = 0.0;
        if (!parseDateStringCommon(text, unixSeconds)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createDateObject(unixSeconds);
        return core::Status::ok();
    }
    if (selector == "locale") {
        frame.generalPurpose[0] = object.associatedToken != 0
            ? object.associatedToken : currentLocaleSingleton();
        return core::Status::ok();
    }
    if (selector == "setLocale:") {
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.associatedToken = frame.generalPurpose[2];
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "timeZone") {
        frame.generalPurpose[0] = object.pointerValue != 0
            ? object.pointerValue : createString("GMT");
        return core::Status::ok();
    }
    if (selector == "setTimeZone:") {
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.pointerValue = frame.generalPurpose[2];
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "formatOptions") {
        frame.generalPurpose[0] =
            static_cast<uint64_t>(object.integerValue);
        return core::Status::ok();
    }
    if (selector == "setFormatOptions:") {
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.integerValue =
                    static_cast<int64_t>(frame.generalPurpose[2]);
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] = createString(
            isIso ? "<NSISO8601DateFormatter>" : "<NSDateFormatter>");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchFileHandleMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithFileDescriptor:" ||
        selector == "initWithFileDescriptor:closeOnDealloc:") {
        const int64_t fd = static_cast<int64_t>(
            static_cast<int32_t>(frame.generalPurpose[2]));
        std::lock_guard lock(state().mutex);
        auto& payload = state().objects[receiver];
        payload.kind = ObjectKind::FileHandle;
        payload.fileDescriptor = fd;
        payload.fileOffset = 0;
        payload.valid = true;
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "fileDescriptor") {
        frame.generalPurpose[0] = object.fileDescriptor >= 0
            ? static_cast<uint64_t>(object.fileDescriptor) : 0;
        return core::Status::ok();
    }
    if (selector == "offsetInFile") {
        frame.generalPurpose[0] = object.fileOffset;
        return core::Status::ok();
    }
    if (selector == "seekToFileOffset:") {
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::FileHandle) {
                found->second.fileOffset = frame.generalPurpose[2];
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "seekToEndOfFile") {
        uint64_t size = 0;
        if (!object.text.empty()) {
            std::error_code error;
            const auto fileSize = std::filesystem::file_size(
                std::filesystem::path(
                    hostPathForFoundationPath(object.text)), error);
            if (!error) size = static_cast<uint64_t>(fileSize);
        }
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::FileHandle) {
                found->second.fileOffset = size;
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "synchronizeFile") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "closeFile" || selector == "closeAndReturnError:") {
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::FileHandle) {
                found->second.valid = false;
            }
        }
        if (selector == "closeAndReturnError:") {
            clearFoundationGuestErrorPointer(frame, frame.generalPurpose[2]);
            frame.generalPurpose[0] = 1;
        } else {
            frame.generalPurpose[0] = 0;
        }
        return core::Status::ok();
    }
    const auto updateOffset = [&](uint64_t newOffset) {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(receiver);
            found != state().objects.end() &&
            found->second.kind == ObjectKind::FileHandle) {
            found->second.fileOffset = newOffset;
        }
    };
    const auto readBytesAtOffset = [&](uint64_t length, bool toEnd,
                                       std::string& bytes) {
        bytes.clear();
        if (object.text.empty()) return true;
        std::ifstream input(
            std::filesystem::u8path(hostPathForFoundationPath(object.text)),
            std::ios::binary);
        if (!input) return false;
        input.seekg(static_cast<std::streamoff>(object.fileOffset));
        if (!input) return false;
        if (toEnd) {
            bytes.assign(std::istreambuf_iterator<char>(input),
                         std::istreambuf_iterator<char>());
            if (bytes.size() > kDataArenaSize) bytes.resize(kDataArenaSize);
        } else {
            const size_t count = static_cast<size_t>(
                (std::min)(length, static_cast<uint64_t>(kDataArenaSize)));
            if (count != 0) {
                bytes.resize(count);
                input.read(bytes.data(), static_cast<std::streamsize>(count));
                const auto got = input.gcount();
                bytes.resize(got > 0 ? static_cast<size_t>(got) : 0);
            }
        }
        return true;
    };
    if (selector == "readDataToEndOfFile" ||
        selector == "availableData" ||
        selector == "readDataToEndOfFileAndReturnError:") {
        std::string bytes;
        const bool ok = readBytesAtOffset(0, true, bytes);
        if (ok) updateOffset(object.fileOffset + bytes.size());
        const uint64_t data = createDataObject(std::move(bytes));
        if (selector == "readDataToEndOfFileAndReturnError:") {
            if (ok) {
                clearFoundationGuestErrorPointer(frame,
                                                 frame.generalPurpose[2]);
            } else {
                writeFoundationGuestErrorToken(frame, frame.generalPurpose[2],
                                               256);
            }
        }
        frame.generalPurpose[0] = data;
        return core::Status::ok();
    }
    if (selector == "readDataOfLength:" ||
        selector == "readDataUpToLength:error:") {
        const uint64_t requested = frame.generalPurpose[2];
        std::string bytes;
        bool ok = readBytesAtOffset(requested, false, bytes);
        if (ok) updateOffset(object.fileOffset + bytes.size());
        else bytes.clear();
        const uint64_t data = createDataObject(std::move(bytes));
        if (selector == "readDataUpToLength:error:") {
            const uint64_t errorPointer = frame.generalPurpose[3];
            if (ok) {
                clearFoundationGuestErrorPointer(frame, errorPointer);
            } else {
                writeFoundationGuestErrorToken(frame, errorPointer, 256);
            }
        }
        frame.generalPurpose[0] = data;
        return core::Status::ok();
    }
    if (selector == "writeData:" || selector == "writeData:error:") {
        std::string bytes;
        {
            std::lock_guard lock(state().mutex);
            const auto dataEntry = state().objects.find(frame.generalPurpose[2]);
            if (dataEntry != state().objects.end() &&
                dataEntry->second.kind == ObjectKind::Data) {
                bytes = dataEntry->second.text;
            }
        }
        bool ok = false;
        if (!object.text.empty()) {
            const std::filesystem::path hostPath(
                hostPathForFoundationPath(object.text));
            std::fstream stream(hostPath,
                                std::ios::in | std::ios::out | std::ios::binary);
            if (!stream) {
                stream.open(hostPath, std::ios::out | std::ios::binary |
                                         std::ios::app);
            }
            if (stream) {
                stream.seekp(static_cast<std::streamoff>(object.fileOffset));
                if (stream) {
                    if (!bytes.empty()) {
                        stream.write(bytes.data(),
                                     static_cast<std::streamsize>(bytes.size()));
                    }
                    stream.flush();
                    ok = static_cast<bool>(stream);
                }
            }
        }
        if (ok) updateOffset(object.fileOffset + bytes.size());
        if (selector == "writeData:error:") {
            clearFoundationGuestErrorPointer(frame, frame.generalPurpose[3]);
            if (!ok) {
                writeFoundationGuestErrorToken(frame, frame.generalPurpose[3],
                                               256);
            }
            frame.generalPurpose[0] = ok ? 1U : 0U;
        } else {
            frame.generalPurpose[0] = 0;
        }
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] =
            createString("<NSFileHandle path=" + object.text + ">");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchDirectoryEnumeratorMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    (void)object;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] = createString("<NSDirectoryEnumerator>");
        return core::Status::ok();
    }
    if (selector == "nextObject") {
        std::string candidate;
        std::string root;
        bool urlMode = false;
        bool found = false;
        {
            std::lock_guard lock(state().mutex);
            const auto entry = state().objects.find(receiver);
            if (entry != state().objects.end() &&
                entry->second.kind == ObjectKind::DirectoryEnumerator) {
                auto& payload = entry->second;
                const size_t total = payload.stringValues.size();
                while (payload.integerValue >= 0 &&
                       static_cast<size_t>(payload.integerValue) < total) {
                    const size_t index =
                        static_cast<size_t>(payload.integerValue);
                    const std::string& current = payload.stringValues[index];
                    if (!payload.valueBytes.empty() &&
                        current.starts_with(payload.valueBytes)) {
                        ++payload.integerValue;
                        continue;
                    }
                    candidate = current;
                    root = payload.text;
                    urlMode = payload.inverted;
                    ++payload.integerValue;
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (urlMode) {
            std::filesystem::path combined(hostPathForFoundationPath(root));
            combined /= hostPathForFoundationPath(candidate);
            frame.generalPurpose[0] =
                createURLObject(combined.generic_string());
        } else {
            frame.generalPurpose[0] = createString(std::move(candidate));
        }
        return core::Status::ok();
    }
    if (selector == "skipDescendants") {
        std::lock_guard lock(state().mutex);
        if (const auto entry = state().objects.find(receiver);
            entry != state().objects.end() &&
            entry->second.kind == ObjectKind::DirectoryEnumerator) {
            auto& payload = entry->second;
            if (payload.integerValue > 0 &&
                static_cast<size_t>(payload.integerValue) <=
                    payload.stringValues.size()) {
                payload.valueBytes =
                    payload.stringValues[static_cast<size_t>(
                        payload.integerValue - 1)] + "/";
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "level") {
        uint64_t level = 0;
        {
            std::lock_guard lock(state().mutex);
            const auto entry = state().objects.find(receiver);
            if (entry != state().objects.end() &&
                entry->second.kind == ObjectKind::DirectoryEnumerator) {
                const auto& payload = entry->second;
                if (payload.integerValue > 0 &&
                    static_cast<size_t>(payload.integerValue) <=
                        payload.stringValues.size()) {
                    const auto& last = payload.stringValues[static_cast<size_t>(
                        payload.integerValue - 1)];
                    level = 1;
                    for (const char ch : last) {
                        if (ch == '/') ++level;
                    }
                }
            }
        }
        frame.generalPurpose[0] = level;
        return core::Status::ok();
    }
    if (selector == "count") {
        uint64_t remaining = 0;
        {
            std::lock_guard lock(state().mutex);
            const auto entry = state().objects.find(receiver);
            if (entry != state().objects.end() &&
                entry->second.kind == ObjectKind::DirectoryEnumerator) {
                const auto& payload = entry->second;
                const size_t total = payload.stringValues.size();
                const size_t index = payload.integerValue < 0
                    ? 0 : static_cast<size_t>(payload.integerValue);
                remaining = index < total ? total - index : 0;
            }
        }
        frame.generalPurpose[0] = remaining;
        return core::Status::ok();
    }
    if (selector == "allObjects") {
        std::vector<std::string> paths;
        std::string root;
        bool urlMode = false;
        {
            std::lock_guard lock(state().mutex);
            const auto entry = state().objects.find(receiver);
            if (entry != state().objects.end() &&
                entry->second.kind == ObjectKind::DirectoryEnumerator) {
                const auto& payload = entry->second;
                const size_t total = payload.stringValues.size();
                const size_t index = payload.integerValue < 0
                    ? 0 : static_cast<size_t>(payload.integerValue);
                root = payload.text;
                urlMode = payload.inverted;
                for (size_t position = index; position < total; ++position) {
                    const auto& current = payload.stringValues[position];
                    if (!payload.valueBytes.empty() &&
                        current.starts_with(payload.valueBytes)) {
                        continue;
                    }
                    paths.push_back(current);
                }
            }
        }
        std::vector<uint64_t> tokens;
        tokens.reserve(paths.size());
        for (const auto& path : paths) {
            uint64_t token = 0;
            if (urlMode) {
                std::filesystem::path combined(hostPathForFoundationPath(root));
                combined /= hostPathForFoundationPath(path);
                token = createURLObject(combined.generic_string());
            } else {
                token = createString(path);
            }
            if (token != 0) tokens.push_back(token);
        }
        frame.generalPurpose[0] = createArray(std::move(tokens));
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchNullMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    (void)object;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "description" || selector == "debugDescription") {
        frame.generalPurpose[0] = createString("<null>");
        return core::Status::ok();
    }
    if (selector == "hash") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "isEqual:") {
        const uint64_t other = frame.generalPurpose[2];
        bool equal = other == receiver;
        if (!equal && other != 0) {
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(other);
            equal = found != state().objects.end() &&
                    found->second.kind == ObjectKind::Null;
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchValueTransformerMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    (void)object;
    if (selector == "init" || selector == "copy" ||
        selector == "copyWithZone:" || selector == "retain" ||
        selector == "autorelease") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "transformedValue:" ||
        selector == "reverseTransformedValue:") {
        frame.generalPurpose[0] = frame.generalPurpose[2];
        return core::Status::ok();
    }
    if (selector == "allowsReverseTransformation") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "transformedValueClass") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "description") {
        frame.generalPurpose[0] = createString("<NSValueTransformer>");
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchFileManagerMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    const auto pathFromToken = [&frame](uint64_t token) {
        std::string text;
        if (win32FoundationStringValue(frame, token, text)) {
            return hostPathForFoundationPath(std::move(text));
        }
        return hostPathForFoundationPath(foundationObjectPath(token));
    };
    const auto clearError = [&frame](uint64_t errorPointer) {
        clearFoundationGuestErrorPointer(frame, errorPointer);
    };
    const auto setError = [&frame](uint64_t errorPointer, int64_t code) {
        writeFoundationGuestErrorToken(frame, errorPointer, code);
    };
    if (selector == "fileExistsAtPath:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        std::error_code error;
        const bool exists = !path.empty() &&
            std::filesystem::exists(std::filesystem::path(path), error);
        if (traceFoundationPlugin() &&
            (path.find("xcplugindata") != std::string::npos ||
             path.find("IDEKit") != std::string::npos)) {
            std::fprintf(stderr, "[MosaicPlugin] fileExistsAtPath %s -> %d\n",
                         path.c_str(), exists ? 1 : 0);
        }
        frame.generalPurpose[0] = exists ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "fileExistsAtPath:isDirectory:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        std::error_code error;
        const auto status = !path.empty()
            ? std::filesystem::status(std::filesystem::path(path), error)
            : std::filesystem::file_status{};
        const bool exists = !error && std::filesystem::exists(status);
        const bool directory = exists && std::filesystem::is_directory(status);
        if (traceFoundationPlugin() &&
            (path.find("xcplugindata") != std::string::npos ||
             path.find("IDEKit") != std::string::npos)) {
            std::fprintf(stderr, "[MosaicPlugin] fileExistsAtPath:isDirectory %s -> exists=%d dir=%d\n",
                         path.c_str(), exists ? 1 : 0, directory ? 1 : 0);
        }
        if (const uint64_t outPointer = frame.generalPurpose[3]; outPointer != 0) {
            if (auto* out = writableGuestBytes(frame, outPointer, 1);
                out != nullptr) {
                *out = directory ? 1U : 0U;
            }
        }
        frame.generalPurpose[0] = exists ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "isReadableFileAtPath:" ||
        selector == "isWritableFileAtPath:" ||
        selector == "isDeletableFileAtPath:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        std::error_code error;
        const bool exists = !path.empty() &&
            std::filesystem::exists(std::filesystem::path(path), error);
        frame.generalPurpose[0] = exists ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "attributesOfItemAtPath:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[3]);
        std::error_code error;
        const std::filesystem::file_status linkStatus =
            path.empty() ? std::filesystem::file_status{}
                         : std::filesystem::symlink_status(
                               std::filesystem::path(path), error);
        if (error || !std::filesystem::exists(linkStatus)) {
            std::error_code existsError;
            const bool exists = !path.empty() &&
                std::filesystem::exists(std::filesystem::path(path),
                                        existsError);
            setError(frame.generalPurpose[3], exists ? 256 : 260);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::unordered_map<std::string, uint64_t> attributes;
        const bool symlink = std::filesystem::is_symlink(linkStatus);
        const bool directory = std::filesystem::is_directory(linkStatus);
        attributes.emplace("NSFileType", createString(
            symlink ? "NSFileTypeSymbolicLink"
                    : (directory ? "NSFileTypeDirectory" : "NSFileTypeRegular")));
        std::error_code sizeError;
        const auto size = std::filesystem::is_regular_file(linkStatus)
            ? std::filesystem::file_size(std::filesystem::path(path), sizeError)
            : 0;
        attributes.emplace("NSFileSize",
                           createNumberObject(std::to_string(sizeError ? 0 : size)));
        std::error_code timeError;
        const auto fileTime = std::filesystem::last_write_time(
            std::filesystem::path(path), timeError);
        double unixSeconds = currentUnixTimeSeconds();
        if (!timeError) {
            const auto delta = fileTime - std::filesystem::file_time_type::clock::now();
            const auto system = std::chrono::system_clock::now() +
                std::chrono::duration_cast<std::chrono::system_clock::duration>(delta);
            unixSeconds = std::chrono::duration<double>(
                system.time_since_epoch()).count();
        }
        const uint64_t modified = createDateObject(unixSeconds);
        attributes.emplace("NSFileModificationDate", modified);
        attributes.emplace("NSFileCreationDate", modified);
        frame.generalPurpose[0] = createDictionary(std::move(attributes));
        return core::Status::ok();
    }
    if (selector == "contentsOfDirectoryAtPath:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[3]);
        std::error_code error;
        std::vector<uint64_t> names;
        if (!path.empty()) {
            std::filesystem::directory_iterator iterator(
                std::filesystem::path(path), error);
            if (!error) {
                for (const auto end = std::filesystem::directory_iterator();
                     iterator != end; iterator.increment(error)) {
                    if (error) break;
                    const std::string name =
                        iterator->path().filename().generic_string();
                    const uint64_t token = createString(name);
                    if (token == 0) break;
                    names.push_back(token);
                }
            }
        }
        if (traceFoundationPlugin() && path.find("PlugIns") != std::string::npos) {
            size_t canvasCount = 0;
            for (const uint64_t token : names) {
                std::string entry;
                if (win32FoundationStringValue(frame, token, entry) &&
                    entry.find("IDECanvas") != std::string::npos) {
                    ++canvasCount;
                }
            }
            std::fprintf(stderr, "[MosaicPlugin] contentsOfDirectoryAtPath %s count=%zu idCanvasEntries=%zu error=%d\n",
                         path.c_str(), names.size(), canvasCount, error ? 1 : 0);
        }
        if (error || path.empty()) {
            setError(frame.generalPurpose[3], 260);
            frame.generalPurpose[0] = 0;
        } else {
            frame.generalPurpose[0] = createArray(std::move(names));
        }
        return core::Status::ok();
    }
    if (selector == "removeItemAtPath:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[3]);
        std::error_code error;
        const bool removed = !path.empty() &&
            std::filesystem::remove_all(std::filesystem::path(path), error) > 0;
        const bool ok = removed && !error;
        if (!ok) {
            std::error_code existsError;
            const bool exists = !path.empty() &&
                std::filesystem::exists(std::filesystem::path(path),
                                        existsError);
            setError(frame.generalPurpose[3], exists ? 512 : 4);
        }
        frame.generalPurpose[0] = ok ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "createDirectoryAtPath:withIntermediateDirectories:attributes:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        const bool intermediate = frame.generalPurpose[3] != 0;
        clearError(frame.generalPurpose[5]);
        std::error_code error;
        bool created = false;
        if (!path.empty()) {
            created = intermediate
                ? std::filesystem::create_directories(std::filesystem::path(path), error)
                : std::filesystem::create_directory(std::filesystem::path(path), error);
        }
        const bool ok = (created || intermediate) && !error;
        if (!ok) {
            setError(frame.generalPurpose[5], 512);
        }
        frame.generalPurpose[0] = ok ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "contentsOfDirectoryAtURL:includingPropertiesForKeys:options:error:") {
        const std::string urlPath = foundationObjectPath(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[6]);
        if (urlPath.empty()) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::error_code error;
        std::vector<uint64_t> urls;
        std::filesystem::directory_iterator iterator(
            std::filesystem::path(hostPathForFoundationPath(urlPath)), error);
        if (!error) {
            for (const auto end = std::filesystem::directory_iterator();
                 iterator != end; iterator.increment(error)) {
                if (error) break;
                const uint64_t token = createURLObject(
                    iterator->path().generic_string());
                if (token == 0) break;
                urls.push_back(token);
            }
        }
        if (error) {
            setError(frame.generalPurpose[6], 260);
            frame.generalPurpose[0] = 0;
        } else {
            frame.generalPurpose[0] = createArray(std::move(urls));
        }
        return core::Status::ok();
    }
    if (selector == "currentDirectoryPath") {
        std::error_code error;
        const auto current = std::filesystem::current_path(error);
        frame.generalPurpose[0] = error
            ? createString("/")
            : createString(normalizeFoundationPath(current.generic_string()));
        return core::Status::ok();
    }
    if (selector == "changeCurrentDirectoryPath:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        std::error_code error;
        if (!path.empty()) std::filesystem::current_path(
            std::filesystem::path(path), error);
        frame.generalPurpose[0] = !error ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "copyItemAtPath:toPath:error:" ||
        selector == "moveItemAtPath:toPath:error:" ||
        selector == "copyItemAtURL:toURL:error:" ||
        selector == "moveItemAtURL:toURL:error:") {
        const bool urls = selector.find("URL:") != std::string_view::npos;
        const bool move = selector.starts_with("moveItem");
        const std::string source = urls
            ? hostPathForFoundationPath(
                  foundationObjectPath(frame.generalPurpose[2]))
            : pathFromToken(frame.generalPurpose[2]);
        const std::string destination = urls
            ? hostPathForFoundationPath(
                  foundationObjectPath(frame.generalPurpose[3]))
            : pathFromToken(frame.generalPurpose[3]);
        clearError(frame.generalPurpose[4]);
        std::error_code error;
        bool ok = false;
        if (source.empty() || destination.empty() ||
            !std::filesystem::exists(std::filesystem::path(source), error) ||
            error) {
            setError(frame.generalPurpose[4], 260);
        } else if (std::filesystem::exists(
                       std::filesystem::path(destination), error) || error) {
            setError(frame.generalPurpose[4], 516);
        } else if (move) {
            std::filesystem::rename(
                std::filesystem::path(source),
                std::filesystem::path(destination), error);
            if (error) {
                error.clear();
                std::filesystem::copy(
                    std::filesystem::path(source),
                    std::filesystem::path(destination),
                    std::filesystem::copy_options::recursive |
                        std::filesystem::copy_options::copy_symlinks,
                    error);
                if (!error) {
                    std::error_code removeError;
                    std::filesystem::remove_all(
                        std::filesystem::path(source), removeError);
                    if (removeError) {
                        error = removeError;
                    }
                }
            }
            ok = !error;
            if (!ok) setError(frame.generalPurpose[4], 512);
        } else {
            std::filesystem::copy(
                std::filesystem::path(source),
                std::filesystem::path(destination),
                std::filesystem::copy_options::recursive |
                    std::filesystem::copy_options::copy_symlinks,
                error);
            ok = !error;
            if (!ok) setError(frame.generalPurpose[4], 512);
        }
        frame.generalPurpose[0] = ok ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "removeItemAtURL:error:") {
        const std::string path = hostPathForFoundationPath(
            foundationObjectPath(frame.generalPurpose[2]));
        clearError(frame.generalPurpose[3]);
        std::error_code error;
        const bool removed = !path.empty() &&
            std::filesystem::remove_all(std::filesystem::path(path), error) > 0;
        const bool ok = removed && !error;
        if (!ok) {
            std::error_code existsError;
            const bool exists = !path.empty() &&
                std::filesystem::exists(std::filesystem::path(path),
                                        existsError);
            setError(frame.generalPurpose[3], exists ? 512 : 4);
        }
        frame.generalPurpose[0] = ok ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "createFileAtPath:contents:attributes:" ||
        selector == "createFileAtPath:contents:attributes:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        const uint64_t contents = frame.generalPurpose[3];
        std::string bytes;
        if (contents != 0) {
            std::lock_guard lock(state().mutex);
            if (const auto entry = state().objects.find(contents);
                entry != state().objects.end() &&
                entry->second.kind == ObjectKind::Data) {
                bytes = entry->second.text;
            }
        }
        clearError(selector.ends_with("error:") ? frame.generalPurpose[5] : 0);
        bool ok = false;
        if (!path.empty()) {
            std::ofstream output(std::filesystem::path(path),
                                 std::ios::binary | std::ios::trunc);
            if (output) {
                output.write(bytes.data(),
                             static_cast<std::streamsize>(bytes.size()));
                ok = static_cast<bool>(output);
            }
        }
        if (!ok && selector.ends_with("error:")) {
            setError(frame.generalPurpose[5], 512);
        }
        frame.generalPurpose[0] = ok ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "contentsAtPath:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        std::string bytes;
        const auto result = readFoundationFileData(path, bytes);
        frame.generalPurpose[0] = result == FoundationFileReadResult::Ok
            ? createDataObject(std::move(bytes)) : 0;
        return core::Status::ok();
    }
    if (selector == "destinationOfSymbolicLinkAtPath:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[3]);
        std::error_code error;
        if (!path.empty()) {
            const auto target = std::filesystem::read_symlink(
                std::filesystem::path(path), error);
            if (!error) {
                frame.generalPurpose[0] =
                    createString(normalizeFoundationPath(target.generic_string()));
                return core::Status::ok();
            }
        }
        setError(frame.generalPurpose[3], 260);
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "createSymbolicLinkAtPath:withDestinationPath:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        const std::string destination =
            pathFromToken(frame.generalPurpose[3]);
        clearError(frame.generalPurpose[4]);
        std::error_code error;
        bool ok = false;
        if (!path.empty() && !destination.empty()) {
            std::filesystem::create_symlink(
                std::filesystem::path(destination),
                std::filesystem::path(path), error);
            ok = !error;
        }
        if (!ok) setError(frame.generalPurpose[4], 512);
        frame.generalPurpose[0] = ok ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "attributesOfFileSystemForPath:error:") {
        const std::string path = pathFromToken(frame.generalPurpose[2]);
        clearError(frame.generalPurpose[3]);
        std::error_code error;
        std::filesystem::space_info space{};
        bool ok = false;
        if (!path.empty()) {
            space = std::filesystem::space(std::filesystem::path(path), error);
            ok = !error;
        }
        if (!ok) {
            setError(frame.generalPurpose[3], 260);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::unordered_map<std::string, uint64_t> attributes;
        attributes.emplace("NSFileSystemSize",
                           createNumberObject(std::to_string(space.capacity)));
        attributes.emplace("NSFileSystemFreeSize",
                           createNumberObject(std::to_string(space.available)));
        attributes.emplace("NSFileSystemNodes",
                           createNumberObject("0"));
        attributes.emplace("NSFileSystemFreeNodes",
                           createNumberObject("0"));
        frame.generalPurpose[0] = createDictionary(std::move(attributes));
        return core::Status::ok();
    }
    if (selector == "subpathsAtPath:" ||
        selector == "subpathsOfDirectoryAtPath:error:") {
        const bool withError = selector == "subpathsOfDirectoryAtPath:error:";
        const uint64_t pathToken = frame.generalPurpose[2];
        const std::string hostPath = pathFromToken(pathToken);
        const uint64_t errorPointer = withError ? frame.generalPurpose[3] : 0;
        if (withError) clearError(errorPointer);
        std::error_code error;
        if (hostPath.empty() ||
            !std::filesystem::is_directory(std::filesystem::path(hostPath),
                                           error) ||
            error) {
            if (withError) setError(errorPointer, 260);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const auto relativePaths = collectFoundationRelativePaths(
            normalizeFoundationPath(hostPath));
        std::vector<uint64_t> tokens;
        tokens.reserve(relativePaths.size());
        for (const auto& relative : relativePaths) {
            const uint64_t token = createString(relative);
            if (token != 0) tokens.push_back(token);
        }
        frame.generalPurpose[0] = createArray(std::move(tokens));
        return core::Status::ok();
    }
    if (selector == "enumeratorAtPath:" ||
        selector == "enumeratorAtURL:includingPropertiesForKeys:options:errorHandler:") {
        const bool urlMode = selector.starts_with("enumeratorAtURL");
        const uint64_t token = frame.generalPurpose[2];
        std::string guestPath;
        std::string hostPath;
        if (urlMode) {
            guestPath = foundationObjectPath(token);
            if (guestPath.empty()) {
                guestPath = foundationPathArgument(frame, token);
            }
            if (guestPath.starts_with("file://")) guestPath.erase(0, 7);
            hostPath = hostPathForFoundationPath(guestPath);
        } else {
            hostPath = pathFromToken(token);
            guestPath = foundationPathArgument(frame, token);
            if (guestPath.empty()) {
                guestPath = normalizeFoundationPath(hostPath);
            }
        }
        std::error_code error;
        if (hostPath.empty() ||
            !std::filesystem::is_directory(std::filesystem::path(hostPath),
                                           error) ||
            error) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        auto relativePaths = collectFoundationRelativePaths(
            normalizeFoundationPath(hostPath));
        frame.generalPurpose[0] = createDirectoryEnumeratorObject(
            std::move(guestPath), std::move(relativePaths), urlMode);
        return core::Status::ok();
    }
    if (selector == "URLsForDirectory:inDomains:") {
        const uint64_t directory = frame.generalPurpose[2];
        const uint64_t domains = frame.generalPurpose[3];
        std::vector<std::string> paths;
        constexpr std::array<uint64_t, 4> kDomains{1U, 2U, 4U, 8U};
        for (const uint64_t domain : kDomains) {
            if ((domains & domain) != 0U) {
                appendDomainPath(paths, directory, domain, true);
            }
        }
        std::vector<uint64_t> urls;
        urls.reserve(paths.size());
        for (auto& path : paths) {
            const uint64_t url = createURLObject(std::move(path));
            if (url != 0) urls.push_back(url);
        }
        frame.generalPurpose[0] = createArray(std::move(urls));
        return core::Status::ok();
    }
    if (selector ==
        "URLForDirectory:inDomain:appropriateForURL:create:error:") {
        const uint64_t directory = frame.generalPurpose[2];
        const uint64_t domain = frame.generalPurpose[3];
        const bool create = frame.generalPurpose[5] != 0;
        const uint64_t errorPointer = frame.generalPurpose[6];
        clearError(errorPointer);
        std::vector<std::string> paths;
        appendDomainPath(paths, directory, domain, true);
        if (paths.empty()) {
            setError(errorPointer, 260);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::string path = std::move(paths.front());
        if (create) {
            std::error_code error;
            std::filesystem::create_directories(
                std::filesystem::path(hostPathForFoundationPath(path)),
                error);
        }
        frame.generalPurpose[0] = createURLObject(std::move(path));
        return core::Status::ok();
    }
    if (selector == "temporaryDirectory") {
        frame.generalPurpose[0] = createURLObject("/tmp");
        return core::Status::ok();
    }
    if (selector == "fileSystemRepresentationWithPath:") {
        std::string path = foundationPathArgument(frame, frame.generalPurpose[2]);
        path = normalizeFoundationPath(std::move(path));
        frame.generalPurpose[0] = allocateFoundationCString(path);
        return core::Status::ok();
    }
    if (selector == "stringWithFileSystemRepresentation:length:") {
        const uint64_t address = frame.generalPurpose[2];
        const uint64_t length = frame.generalPurpose[3];
        if (length > (1U << 24)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (length == 0) {
            frame.generalPurpose[0] = createString({});
            return core::Status::ok();
        }
        const auto* bytes = readableGuestBytes(
            frame, address, static_cast<size_t>(length));
        if (bytes == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createString(std::string(
            reinterpret_cast<const char*>(bytes),
            static_cast<size_t>(length)));
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchURLMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "copy" || selector == "copyWithZone:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    auto setURLPath = [&](std::string path) {
        path = normalizeFoundationPath(std::move(path));
        std::lock_guard lock(state().mutex);
        auto& payload = state().objects[receiver];
        payload.kind = ObjectKind::URL;
        payload.text = std::move(path);
    };
    if (selector == "initWithString:") {
        std::string path;
        (void)win32FoundationStringValue(
            frame, frame.generalPurpose[2], path);
        if (path.starts_with("file://")) path.erase(0, 7);
        setURLPath(std::move(path));
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initWithString:relativeToURL:") {
        std::string path;
        (void)win32FoundationStringValue(
            frame, frame.generalPurpose[2], path);
        if (path.starts_with("file://")) path.erase(0, 7);
        if (path.find("://") == std::string::npos) {
            path = resolveFoundationFileURLPath(
                std::move(path), frame.generalPurpose[3]);
        }
        setURLPath(std::move(path));
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "initFileURLWithPath:" ||
        selector == "initFileURLWithPath:isDirectory:" ||
        selector == "initFileURLWithPath:isDirectory:relativeToURL:") {
        std::string path;
        (void)win32FoundationStringValue(
            frame, frame.generalPurpose[2], path);
        if (path.starts_with("file://")) path.erase(0, 7);
        if (selector == "initFileURLWithPath:isDirectory:relativeToURL:") {
            path = resolveFoundationFileURLPath(
                std::move(path), frame.generalPurpose[4]);
        }
        setURLPath(std::move(path));
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector ==
        "initFileURLWithFileSystemRepresentation:isDirectory:relativeToURL:") {
        std::string path;
        const auto status = readGuestCString(
            frame, frame.generalPurpose[2], path,
            "NSURL file system representation");
        if (!status) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        path = resolveFoundationFileURLPath(
            std::move(path), frame.generalPurpose[4]);
        setURLPath(std::move(path));
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "path" || selector == "relativePath" ||
        selector == "description" || selector == "absoluteString") {
        std::string text = object.text;
        if (selector == "absoluteString" &&
            !text.starts_with("file://") && !text.empty() &&
            (text.front() == '/' || (text.size() > 1 && text[1] == ':'))) {
            text = "file://" + text;
        }
        frame.generalPurpose[0] = createString(std::move(text));
        return core::Status::ok();
    }
    if (selector == "isFileURL") {
        const bool file = !object.text.empty() &&
            (object.text.front() == '/' ||
             (object.text.size() > 1 && object.text[1] == ':'));
        frame.generalPurpose[0] = file ? 1 : 0;
        return core::Status::ok();
    }
    if (selector == "fileReferenceURL" || selector == "filePathURL") {
        frame.generalPurpose[0] = createURLObject(object.text);
        return core::Status::ok();
    }
    if (selector == "getFileSystemRepresentation:maxLength:") {
        const uint64_t buffer = frame.generalPurpose[2];
        const uint64_t capacity = frame.generalPurpose[3];
        const std::string text = hostPathForFoundationPath(object.text);
        if (buffer == 0 || capacity == 0 ||
            text.size() + 1U > capacity) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        auto* out = writableGuestBytes(
            frame, buffer, static_cast<size_t>(capacity));
        if (out == nullptr) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::memcpy(out, text.c_str(), text.size() + 1U);
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "lastPathComponent") {
        frame.generalPurpose[0] = createString(
            std::filesystem::path(hostPathForFoundationPath(object.text))
                .filename().generic_string());
        return core::Status::ok();
    }
    if (selector == "pathExtension") {
        frame.generalPurpose[0] = createString(
            std::filesystem::path(hostPathForFoundationPath(object.text))
                .extension().string().erase(0, 1));
        return core::Status::ok();
    }
    if (selector == "URLByAppendingPathComponent:" ||
        selector == "URLByAppendingPathComponent:isDirectory:" ||
        selector == "URLByAppendingPathExtension:") {
        std::string component;
        (void)win32FoundationStringValue(frame, frame.generalPurpose[2], component);
        std::filesystem::path path(hostPathForFoundationPath(object.text));
        if (selector == "URLByAppendingPathExtension:") path += "." + component;
        else path /= component;
        frame.generalPurpose[0] = createURLObject(path.generic_string());
        return core::Status::ok();
    }
    if (selector == "URLByDeletingLastPathComponent" ||
        selector == "URLByDeletingPathExtension") {
        std::filesystem::path path(hostPathForFoundationPath(object.text));
        if (selector == "URLByDeletingLastPathComponent") path = path.parent_path();
        else path = path.replace_extension();
        frame.generalPurpose[0] = createURLObject(path.generic_string());
        return core::Status::ok();
    }
    if (selector == "standardizedFileURL" || selector == "standardizedURL" ||
        selector == "URLByStandardizingPath") {
        std::filesystem::path path(hostPathForFoundationPath(object.text));
        frame.generalPurpose[0] = createURLObject(path.lexically_normal().generic_string());
        return core::Status::ok();
    }
    if (selector == "URLByResolvingSymlinksInPath") {
        const std::filesystem::path path(hostPathForFoundationPath(object.text));
        std::error_code error;
        const std::filesystem::path resolved =
            std::filesystem::weakly_canonical(path, error);
        const std::string result = (error || resolved.empty())
            ? path.lexically_normal().generic_string()
            : resolved.generic_string();
        frame.generalPurpose[0] = createURLObject(result);
        return core::Status::ok();
    }
    if (selector == "pathComponents") {
        std::vector<uint64_t> components;
        const std::string pathText = normalizeFoundationPath(object.text);
        size_t start = 0;
        if (!pathText.empty() && pathText.front() == '/') {
            components.push_back(createString("/"));
            while (start < pathText.size() && pathText[start] == '/') ++start;
        }
        while (start < pathText.size()) {
            const size_t slash = pathText.find('/', start);
            const size_t end = slash == std::string::npos
                ? pathText.size() : slash;
            if (end > start) {
                components.push_back(
                    createString(pathText.substr(start, end - start)));
            }
            if (slash == std::string::npos) break;
            start = slash + 1;
        }
        frame.generalPurpose[0] = createArray(std::move(components));
        return core::Status::ok();
    }
    if (selector == "hash") {
        frame.generalPurpose[0] = std::hash<std::string>{}(object.text);
        return core::Status::ok();
    }
    if (selector == "isEqual:" || selector == "isEqualToURL:") {
        bool equal = receiver == frame.generalPurpose[2];
        if (!equal) {
            std::lock_guard lock(state().mutex);
            if (const auto other = state().objects.find(frame.generalPurpose[2]);
                other != state().objects.end() &&
                other->second.kind == ObjectKind::URL) {
                equal = normalizeFoundationPath(other->second.text) ==
                        normalizeFoundationPath(object.text);
            }
        }
        frame.generalPurpose[0] = equal ? 1U : 0U;
        return core::Status::ok();
    }
    const auto resourceValueForKey = [&](const std::string& key,
                                         uint64_t& token) -> bool {
        token = 0;
        const std::filesystem::path path(
            hostPathForFoundationPath(object.text));
        std::error_code error;
        const std::filesystem::file_status linkStatus =
            object.text.empty()
                ? std::filesystem::file_status{}
                : std::filesystem::symlink_status(path, error);
        const bool linkError = static_cast<bool>(error);
        error.clear();
        const std::filesystem::file_status status =
            object.text.empty()
                ? std::filesystem::file_status{}
                : std::filesystem::status(path, error);
        const bool statusError = static_cast<bool>(error);
        const bool exists = !statusError && std::filesystem::exists(status);
        const bool isDirectory =
            exists && std::filesystem::is_directory(status);
        const bool isRegular =
            exists && std::filesystem::is_regular_file(status);
        if (key == "NSURLIsDirectoryKey") {
            token = createNumberObject(isDirectory ? "1" : "0");
            return token != 0;
        }
        if (key == "NSURLIsRegularFileKey") {
            token = createNumberObject(isRegular ? "1" : "0");
            return token != 0;
        }
        if (key == "NSURLFileSizeKey" || key == "NSURLTotalFileSizeKey") {
            std::error_code sizeError;
            const auto size = isRegular
                ? std::filesystem::file_size(path, sizeError) : 0;
            token = createNumberObject(
                std::to_string(sizeError ? 0 : size));
            return token != 0;
        }
        if (key == "NSURLNameKey") {
            const std::string name = path.filename().generic_string();
            token = createString(name.empty() ? object.text : name);
            return token != 0;
        }
        if (key == "NSURLPathKey") {
            token = createString(normalizeFoundationPath(object.text));
            return token != 0;
        }
        if (key == "NSURLIsSymbolicLinkKey") {
            token = createNumberObject(
                (!linkError && std::filesystem::is_symlink(linkStatus))
                    ? "1" : "0");
            return token != 0;
        }
        if (key == "NSURLIsExecutableKey" || key == "NSURLIsReadableKey" ||
            key == "NSURLIsWritableKey") {
            token = createNumberObject(exists ? "1" : "0");
            return token != 0;
        }
        if (key == "NSURLIsPackageKey") {
            bool package = false;
            if (isDirectory) {
                const std::string extension = path.extension().string();
                package = extension == ".app" || extension == ".bundle" ||
                          extension == ".framework" || extension == ".plugin" ||
                          extension == ".xpc" || extension == ".kext";
            }
            token = createNumberObject(package ? "1" : "0");
            return token != 0;
        }
        if (key == "NSURLFileResourceTypeKey") {
            const char* type =
                (!linkError && std::filesystem::is_symlink(linkStatus))
                ? "NSURLFileResourceTypeSymbolicLink"
                : (isDirectory ? "NSURLFileResourceTypeDirectory"
                   : (isRegular ? "NSURLFileResourceTypeRegular"
                                : "NSURLFileResourceTypeUnknown"));
            token = createString(type);
            return token != 0;
        }
        if (key == "NSURLContentModificationDateKey" ||
            key == "NSURLCreationDateKey") {
            std::error_code timeError;
            const auto fileTime =
                std::filesystem::last_write_time(path, timeError);
            double unixSeconds = currentUnixTimeSeconds();
            if (!timeError) {
                const auto delta = fileTime -
                    std::filesystem::file_time_type::clock::now();
                const auto system = std::chrono::system_clock::now() +
                    std::chrono::duration_cast<
                        std::chrono::system_clock::duration>(delta);
                unixSeconds = std::chrono::duration<double>(
                    system.time_since_epoch()).count();
            }
            token = createDateObject(unixSeconds);
            return token != 0;
        }
        if (key == "NSURLParentDirectoryURLKey") {
            token = createURLObject(path.parent_path().generic_string());
            return token != 0;
        }
        return false;
    };
    if (selector == "getResourceValue:forKey:error:") {
        std::string key;
        const bool haveKey = win32FoundationStringValue(
            frame, frame.generalPurpose[3], key);
        uint64_t valueToken = 0;
        bool ok = haveKey && resourceValueForKey(key, valueToken);
        if (ok) {
            const uint64_t valuePointer = frame.generalPurpose[2];
            if (valuePointer != 0) {
                auto* out = writableGuestBytes(
                    frame, valuePointer, sizeof(valueToken));
                if (out != nullptr) {
                    std::memcpy(out, &valueToken, sizeof(valueToken));
                } else {
                    ok = false;
                }
            }
        }
        clearFoundationGuestErrorPointer(frame, frame.generalPurpose[4]);
        frame.generalPurpose[0] = ok ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "resourceValuesForKeys:error:") {
        std::vector<uint64_t> keys;
        {
            std::lock_guard lock(state().mutex);
            if (const auto entry =
                    state().objects.find(frame.generalPurpose[2]);
                entry != state().objects.end() &&
                entry->second.kind == ObjectKind::Array) {
                keys = entry->second.values;
            }
        }
        std::unordered_map<std::string, uint64_t> values;
        for (const uint64_t keyToken : keys) {
            std::string key;
            if (!win32FoundationStringValue(frame, keyToken, key)) continue;
            uint64_t valueToken = 0;
            if (resourceValueForKey(key, valueToken) && valueToken != 0) {
                values.insert_or_assign(std::move(key), valueToken);
            }
        }
        clearFoundationGuestErrorPointer(frame, frame.generalPurpose[3]);
        frame.generalPurpose[0] = createDictionary(std::move(values));
        return core::Status::ok();
    }
    if (selector == "checkResourceIsReachableAndReturnError:") {
        std::error_code error;
        const bool exists = !object.text.empty() &&
            std::filesystem::exists(
                std::filesystem::path(hostPathForFoundationPath(object.text)), error);
        clearFoundationGuestErrorPointer(frame, frame.generalPurpose[2]);
        frame.generalPurpose[0] = exists ? 1 : 0;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchMapTableMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init" || selector == "initWithKeyOptions:valueOptions:capacity:") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "count") {
        std::lock_guard lock(state().mutex);
        const auto table = state().mapTables.find(receiver);
        frame.generalPurpose[0] = table == state().mapTables.end()
            ? 0 : table->second.entries.size();
        return core::Status::ok();
    }
    if (selector == "objectForKey:") {
        const uint64_t key = frame.generalPurpose[2];
        std::lock_guard lock(state().mutex);
        uint64_t value = 0;
        const auto table = state().mapTables.find(receiver);
        if (table != state().mapTables.end()) {
            for (const auto& entry : table->second.entries) {
                if (entry.first == key) { value = entry.second; break; }
            }
        }
        frame.generalPurpose[0] = value;
        return core::Status::ok();
    }
    if (selector == "setObject:forKey:") {
        const uint64_t value = frame.generalPurpose[2];
        const uint64_t key = frame.generalPurpose[3];
        std::lock_guard lock(state().mutex);
        auto& entries = state().mapTables[receiver].entries;
        const auto found = std::find_if(entries.begin(), entries.end(),
            [&](const auto& entry) { return entry.first == key; });
        if (value == 0) {
            if (found != entries.end()) entries.erase(found);
        } else if (found != entries.end()) {
            found->second = value;
        } else {
            entries.emplace_back(key, value);
        }
        return core::Status::ok();
    }
    if (selector == "objectEnumerator" || selector == "keyEnumerator") {
        std::vector<uint64_t> values;
        {
            std::lock_guard lock(state().mutex);
            const auto table = state().mapTables.find(receiver);
            if (table != state().mapTables.end()) {
                values.reserve(table->second.entries.size());
                for (const auto& entry : table->second.entries) {
                    values.push_back(selector == "keyEnumerator"
                                         ? entry.first
                                         : entry.second);
                }
            }
        }
        frame.generalPurpose[0] = createEnumeratorObject(std::move(values));
        return core::Status::ok();
    }
    if (selector == "removeObjectForKey:") {
        const uint64_t key = frame.generalPurpose[2];
        std::lock_guard lock(state().mutex);
        auto& entries = state().mapTables[receiver].entries;
        entries.erase(std::remove_if(entries.begin(), entries.end(),
            [&](const auto& entry) { return entry.first == key; }),
            entries.end());
        return core::Status::ok();
    }
    if (selector == "removeAllObjects") {
        std::lock_guard lock(state().mutex);
        state().mapTables[receiver].entries.clear();
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchProcessInfoMessage(
    exec::AArch64GuestServiceCallFrame& frame, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init") return core::Status::ok();
    if (selector == "processName") {
        frame.generalPurpose[0] = processNameObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSProcessInfo processName allocation failed");
        }
        return core::Status::ok();
    }
    if (selector == "environment") {
        frame.generalPurpose[0] = processEnvironmentObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSProcessInfo environment allocation failed");
        }
        return core::Status::ok();
    }
    if (selector == "operatingSystemVersion") {
        const auto version = guestOperatingSystemVersion();
        auto* destination = writableGuestBytes(
            frame, frame.indirectResult, sizeof(version));
        if (destination == nullptr) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "NSProcessInfo operatingSystemVersion result is not writable");
        }
        std::memcpy(destination, version.data(), sizeof(version));
        return core::Status::ok();
    }
    if (selector == "operatingSystemVersionString") {
        frame.generalPurpose[0] = createString("Version 26.0 (Build 27C)");
        return core::Status::ok();
    }
    if (selector == "systemUptime") {
        const double seconds = std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        std::memcpy(&frame.vectors[0][0], &seconds, sizeof(seconds));
        return core::Status::ok();
    }
    if (selector == "processorCount" || selector == "activeProcessorCount") {
        const unsigned count = std::thread::hardware_concurrency();
        frame.generalPurpose[0] = count == 0 ? 4U : count;
        return core::Status::ok();
    }
    if (selector == "physicalMemory") {
        frame.generalPurpose[0] = 16ULL * 1024ULL * 1024ULL * 1024ULL;
        return core::Status::ok();
    }
    if (selector == "processIdentifier") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "hostName" || selector == "globallyUniqueString") {
        frame.generalPurpose[0] = createString(
            selector == "hostName" ? "localhost" : "Mosaic-1");
        return core::Status::ok();
    }
    if (selector == "arguments") {
        frame.generalPurpose[0] = createArray({processNameObject()});
        return core::Status::ok();
    }
    if (selector == "userName") {
        const char* user = std::getenv("USER");
        if (user == nullptr || *user == '\0') user = std::getenv("USERNAME");
        if (user == nullptr || *user == '\0') user = "mobile";
        frame.generalPurpose[0] = createString(user);
        return core::Status::ok();
    }
    if (selector == "homeDirectory") {
        frame.generalPurpose[0] = createString(guestHome());
        return core::Status::ok();
    }
    if (selector == "operatingSystemName") {
        frame.generalPurpose[0] = createString("NSMACHOperatingSystem");
        return core::Status::ok();
    }
    if (selector == "isOperatingSystemAtLeastVersion:") {
        int64_t major = 0;
        int64_t minor = 0;
        int64_t patch = 0;
        bool readable = false;
        if (const auto* bytes =
                readableGuestBytes(frame, frame.generalPurpose[2], 24);
            bytes != nullptr) {
            std::memcpy(&major, bytes, sizeof(int64_t));
            std::memcpy(&minor, bytes + 8, sizeof(int64_t));
            std::memcpy(&patch, bytes + 16, sizeof(int64_t));
            readable = true;
        } else if (const auto* bytes =
                       readableGuestBytes(frame, frame.generalPurpose[2], 12);
                   bytes != nullptr) {
            uint32_t fields[3]{};
            std::memcpy(fields, bytes, sizeof(fields));
            major = fields[0];
            minor = fields[1];
            patch = fields[2];
            readable = true;
        }
        const auto current = guestOperatingSystemVersion();
        const bool atLeast = readable &&
            (current[0] > major ||
             (current[0] == major &&
              (current[1] > minor ||
               (current[1] == minor && current[2] >= patch))));
        frame.generalPurpose[0] = atLeast ? 1U : 0U;
        return core::Status::ok();
    }
    if (selector == "beginActivityWithOptions:reason:") {
        frame.generalPurpose[0] = createGenericTokenObject();
        return core::Status::ok();
    }
    if (selector == "endActivity:") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "performActivityWithOptions:reason:usingBlock:") {
        const uint64_t block = frame.generalPurpose[4];
        frame.generalPurpose[0] = 0;
        if (block == 0) return core::Status::ok();
        uint64_t ignored = 0;
        return invokeFoundationGuestBlock(frame, block, {}, 0, ignored);
    }
    if (selector == "thermalState") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "isLowPowerModeEnabled") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchThreadMessage(
    exec::AArch64GuestServiceCallFrame& frame, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init") return core::Status::ok();
    if (selector == "threadDictionary") {
        frame.generalPurpose[0] = threadDictionaryObject();
        if (frame.generalPurpose[0] == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "NSThread threadDictionary allocation failed");
        }
        return core::Status::ok();
    }
    if (selector == "isMainThread") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "name") {
        frame.generalPurpose[0] = processNameObject();
        return core::Status::ok();
    }
    if (selector == "description" || selector == "debugDescription") {
        frame.generalPurpose[0] = processNameObject();
        if (frame.generalPurpose[0] == 0) {
            frame.generalPurpose[0] = createString("NSThread");
        }
        return core::Status::ok();
    }
    if (selector == "setName:") {
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchUserDefaultsMessage(
    exec::AArch64GuestServiceCallFrame& frame, std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "init") {
        return core::Status::ok();
    }
    if (selector == "synchronize") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "registerDefaults:") {
        const uint64_t dictionaryToken = frame.generalPurpose[2];
        if (dictionaryToken == 0) return core::Status::ok();
        std::lock_guard lock(state().mutex);
        const auto dictionary = state().objects.find(dictionaryToken);
        if (dictionary == state().objects.end() ||
            dictionary->second.kind != ObjectKind::Dictionary) {
            return core::Status::ok();
        }
        const auto values = dictionary->second.keyedValues;
        for (const auto& [registeredKey, value] : values) {
            if (state().defaultObjects.contains(registeredKey) ||
                state().defaultScalars.contains(registeredKey) ||
                state().defaultDoubles.contains(registeredKey)) {
                continue;
            }
            state().defaultObjects.insert_or_assign(registeredKey, value);
        }
        return core::Status::ok();
    }

    std::string key;
    if (selector == "objectForKey:" || selector == "stringForKey:" ||
        selector == "stringArrayForKey:" ||
        selector == "arrayForKey:" || selector == "dictionaryForKey:" ||
        selector == "dataForKey:" ||
        selector == "boolForKey:" || selector == "integerForKey:" ||
        selector == "doubleForKey:" || selector == "floatForKey:" ||
        selector == "removeObjectForKey:") {
        if (!defaultsKey(frame, frame.generalPurpose[2], key)) {
            frame.generalPurpose[0] = 0;
            if (selector == "doubleForKey:" || selector == "floatForKey:") {
                double zero = 0.0;
                std::memcpy(&frame.vectors[0][0], &zero, sizeof(zero));
                frame.vectors[0][1] = 0;
            }
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        if (selector == "removeObjectForKey:") {
            state().defaultObjects.erase(key);
            state().defaultScalars.erase(key);
            state().defaultDoubles.erase(key);
            return core::Status::ok();
        }
        if (selector == "objectForKey:" || selector == "stringForKey:" ||
            selector == "stringArrayForKey:" ||
            selector == "arrayForKey:" || selector == "dictionaryForKey:" ||
            selector == "dataForKey:") {
            const auto found = state().defaultObjects.find(key);
            uint64_t value =
                found == state().defaultObjects.end() ? 0 : found->second;
            if (selector == "stringArrayForKey:" && value != 0) {
                const auto payload = state().objects.find(value);
                if (payload == state().objects.end() ||
                    (payload->second.kind != ObjectKind::Array &&
                     payload->second.kind != ObjectKind::Set)) {
                    value = 0;
                }
            } else if (selector == "dataForKey:" && value != 0) {
                const auto payload = state().objects.find(value);
                if (payload == state().objects.end() ||
                    payload->second.kind != ObjectKind::Data) {
                    value = 0;
                }
            }
            frame.generalPurpose[0] = value;
        } else if (selector == "doubleForKey:" || selector == "floatForKey:") {
            double value = 0.0;
            if (const auto found = state().defaultDoubles.find(key);
                found != state().defaultDoubles.end()) {
                value = found->second;
            } else if (const auto scalar = state().defaultScalars.find(key);
                       scalar != state().defaultScalars.end()) {
                value = static_cast<double>(scalar->second);
            } else if (const auto object = state().defaultObjects.find(key);
                       object != state().defaultObjects.end()) {
                if (const auto payload = state().objects.find(object->second);
                    payload != state().objects.end()) {
                    if (payload->second.kind == ObjectKind::Number) {
                        value = std::strtod(payload->second.text.c_str(), nullptr);
                    } else if (payload->second.kind == ObjectKind::String) {
                        value = std::strtod(payload->second.text.c_str(), nullptr);
                    }
                }
            }
            std::memcpy(&frame.vectors[0][0], &value, sizeof(value));
            frame.vectors[0][1] = 0;
        } else {
            if (const auto found = state().defaultScalars.find(key);
                found != state().defaultScalars.end()) {
                frame.generalPurpose[0] = found->second;
            } else if (const auto found = state().defaultDoubles.find(key);
                       found != state().defaultDoubles.end()) {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    static_cast<int64_t>(found->second));
            } else {
                uint64_t result = 0;
                if (const auto object = state().defaultObjects.find(key);
                    object != state().defaultObjects.end()) {
                    if (const auto payload = state().objects.find(object->second);
                        payload != state().objects.end()) {
                        if (payload->second.kind == ObjectKind::Number) {
                            if (selector == "boolForKey:") {
                                result = (payload->second.text == "1" ||
                                          payload->second.text == "true" ||
                                          payload->second.text == "YES" ||
                                          std::strtod(payload->second.text.c_str(),
                                                      nullptr) != 0.0) ? 1U : 0U;
                            } else {
                                result = static_cast<uint64_t>(
                                    std::strtoll(payload->second.text.c_str(),
                                                 nullptr, 10));
                            }
                        } else if (payload->second.kind == ObjectKind::String) {
                            if (selector == "boolForKey:") {
                                result = (payload->second.text == "YES" ||
                                          payload->second.text == "true" ||
                                          payload->second.text == "1") ? 1U : 0U;
                            } else {
                                result = static_cast<uint64_t>(std::strtoll(
                                    payload->second.text.c_str(), nullptr, 10));
                            }
                        }
                    }
                }
                frame.generalPurpose[0] = result;
            }
        }
        return core::Status::ok();
    }

    if (selector == "setObject:forKey:" || selector == "setBool:forKey:" ||
        selector == "setInteger:forKey:" || selector == "setDouble:forKey:" ||
        selector == "setFloat:forKey:") {
        auto keyToken = frame.generalPurpose[3];
        if (selector == "setDouble:forKey:" || selector == "setFloat:forKey:") {
            // ObjC arm64 passes the scalar in v0 and the key in x2.
            keyToken = frame.generalPurpose[2];
        }
        if (!defaultsKey(frame, keyToken, key))
            return core::Status::ok();
        std::lock_guard lock(state().mutex);
        if (selector == "setObject:forKey:") {
            if (frame.generalPurpose[2] == 0) state().defaultObjects.erase(key);
            else state().defaultObjects.insert_or_assign(key, frame.generalPurpose[2]);
            state().defaultScalars.erase(key);
            state().defaultDoubles.erase(key);
        } else if (selector == "setDouble:forKey:" || selector == "setFloat:forKey:") {
            double value = 0.0;
            std::memcpy(&value, &frame.vectors[0][0], sizeof(value));
            state().defaultDoubles.insert_or_assign(key, value);
            state().defaultScalars.erase(key);
            state().defaultObjects.erase(key);
        } else {
            state().defaultScalars.insert_or_assign(key, frame.generalPurpose[2]);
            state().defaultObjects.erase(key);
            state().defaultDoubles.erase(key);
        }
        return core::Status::ok();
    }

    if (selector == "dictionaryRepresentation") {
        std::unordered_map<std::string, uint64_t> objects;
        std::unordered_map<std::string, uint64_t> scalars;
        std::unordered_map<std::string, double> doubles;
        {
            std::lock_guard lock(state().mutex);
            objects = state().defaultObjects;
            scalars = state().defaultScalars;
            doubles = state().defaultDoubles;
        }
        std::unordered_map<std::string, uint64_t> values;
        for (const auto& [entryKey, value] : objects) {
            values.insert_or_assign(entryKey, value);
        }
        for (const auto& [entryKey, value] : scalars) {
            const uint64_t number = createNumberObject(
                std::to_string(static_cast<int64_t>(value)));
            if (number != 0) values.insert_or_assign(entryKey, number);
        }
        for (const auto& [entryKey, value] : doubles) {
            char buffer[64]{};
            std::snprintf(buffer, sizeof(buffer), "%.17g", value);
            const uint64_t number = createNumberObject(buffer);
            if (number != 0) values.insert_or_assign(entryKey, number);
        }
        frame.generalPurpose[0] = createDictionary(std::move(values));
        return core::Status::ok();
    }
    if (selector == "setValue:forKey:") {
        if (!defaultsKey(frame, frame.generalPurpose[3], key)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        if (frame.generalPurpose[2] == 0) {
            state().defaultObjects.erase(key);
        } else {
            state().defaultObjects.insert_or_assign(key, frame.generalPurpose[2]);
        }
        state().defaultScalars.erase(key);
        state().defaultDoubles.erase(key);
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "valueForKey:") {
        if (!defaultsKey(frame, frame.generalPurpose[2], key)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        uint64_t objectToken = 0;
        bool haveScalar = false;
        int64_t scalarValue = 0;
        bool haveDouble = false;
        double doubleValue = 0.0;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().defaultObjects.find(key);
                found != state().defaultObjects.end()) {
                objectToken = found->second;
            } else if (const auto found = state().defaultScalars.find(key);
                       found != state().defaultScalars.end()) {
                haveScalar = true;
                scalarValue = static_cast<int64_t>(found->second);
            } else if (const auto found = state().defaultDoubles.find(key);
                       found != state().defaultDoubles.end()) {
                haveDouble = true;
                doubleValue = found->second;
            }
        }
        if (objectToken == 0 && haveScalar) {
            objectToken = createNumberObject(std::to_string(scalarValue));
        } else if (objectToken == 0 && haveDouble) {
            char buffer[64]{};
            std::snprintf(buffer, sizeof(buffer), "%.17g", doubleValue);
            objectToken = createNumberObject(buffer);
        }
        frame.generalPurpose[0] = objectToken;
        return core::Status::ok();
    }
    if (selector == "URLForKey:") {
        if (!defaultsKey(frame, frame.generalPurpose[2], key)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        uint64_t stored = 0;
        ObjectKind kind = ObjectKind::Generic;
        std::string text;
        {
            std::lock_guard lock(state().mutex);
            const auto found = state().defaultObjects.find(key);
            if (found != state().defaultObjects.end()) {
                stored = found->second;
                if (const auto payload = state().objects.find(stored);
                    payload != state().objects.end()) {
                    kind = payload->second.kind;
                    text = payload->second.text;
                }
            }
        }
        if (kind == ObjectKind::URL) {
            frame.generalPurpose[0] = stored;
        } else if (kind == ObjectKind::String) {
            if (text.starts_with("file://")) text.erase(0, 7);
            frame.generalPurpose[0] = createURLObject(std::move(text));
        } else {
            frame.generalPurpose[0] = 0;
        }
        return core::Status::ok();
    }
    if (selector == "setURL:forKey:") {
        if (!defaultsKey(frame, frame.generalPurpose[3], key)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        if (frame.generalPurpose[2] == 0) {
            state().defaultObjects.erase(key);
        } else {
            state().defaultObjects.insert_or_assign(key, frame.generalPurpose[2]);
        }
        state().defaultScalars.erase(key);
        state().defaultDoubles.erase(key);
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "persistentDomainForName:") {
        std::string domain;
        if (!defaultsKey(frame, frame.generalPurpose[2], domain)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::unordered_map<std::string, uint64_t> values;
        bool foundDomain = false;
        {
            std::lock_guard lock(state().mutex);
            const auto found = state().persistentDomains.find(domain);
            if (found != state().persistentDomains.end()) {
                values = found->second;
                foundDomain = true;
            }
        }
        frame.generalPurpose[0] =
            foundDomain ? createDictionary(std::move(values)) : 0;
        return core::Status::ok();
    }
    if (selector == "setPersistentDomain:forName:") {
        std::string domain;
        if (!defaultsKey(frame, frame.generalPurpose[3], domain)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        const uint64_t dictionaryToken = frame.generalPurpose[2];
        std::lock_guard lock(state().mutex);
        if (dictionaryToken == 0) {
            state().persistentDomains.erase(domain);
        } else {
            const auto dictionary = state().objects.find(dictionaryToken);
            if (dictionary != state().objects.end() &&
                dictionary->second.kind == ObjectKind::Dictionary) {
                state().persistentDomains.insert_or_assign(
                    domain, dictionary->second.keyedValues);
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "removePersistentDomainForName:") {
        std::string domain;
        if (defaultsKey(frame, frame.generalPurpose[2], domain)) {
            std::lock_guard lock(state().mutex);
            state().persistentDomains.erase(domain);
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "objectForKey:inDomain:") {
        std::string domain;
        if (!defaultsKey(frame, frame.generalPurpose[2], key) ||
            !defaultsKey(frame, frame.generalPurpose[3], domain)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        uint64_t value = 0;
        if (const auto foundDomain = state().persistentDomains.find(domain);
            foundDomain != state().persistentDomains.end()) {
            const auto found = foundDomain->second.find(key);
            if (found != foundDomain->second.end()) value = found->second;
        }
        if (value == 0) {
            if (const auto found = state().defaultObjects.find(key);
                found != state().defaultObjects.end()) {
                value = found->second;
            }
        }
        frame.generalPurpose[0] = value;
        return core::Status::ok();
    }
    if (selector == "setObject:forKey:inDomain:") {
        std::string domain;
        if (!defaultsKey(frame, frame.generalPurpose[3], key) ||
            !defaultsKey(frame, frame.generalPurpose[4], domain)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::lock_guard lock(state().mutex);
        auto& domainValues = state().persistentDomains[domain];
        if (frame.generalPurpose[2] == 0) {
            domainValues.erase(key);
        } else {
            domainValues.insert_or_assign(key, frame.generalPurpose[2]);
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "addSuiteNamed:" || selector == "removeSuiteNamed:" ||
        selector == "setVolatileDomain:forName:") {
        if (selector == "setVolatileDomain:forName:") {
            std::string domain;
            if (defaultsKey(frame, frame.generalPurpose[3], domain)) {
                const uint64_t dictionaryToken = frame.generalPurpose[2];
                std::lock_guard lock(state().mutex);
                if (dictionaryToken == 0) {
                    state().persistentDomains.erase(domain);
                } else if (const auto dictionary =
                               state().objects.find(dictionaryToken);
                           dictionary != state().objects.end() &&
                           dictionary->second.kind == ObjectKind::Dictionary) {
                    state().persistentDomains.insert_or_assign(
                        domain, dictionary->second.keyedValues);
                }
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "volatileDomainForName:") {
        std::string domain;
        if (!defaultsKey(frame, frame.generalPurpose[2], domain)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        std::unordered_map<std::string, uint64_t> values;
        bool foundDomain = false;
        {
            std::lock_guard lock(state().mutex);
            const auto found = state().persistentDomains.find(domain);
            if (found != state().persistentDomains.end()) {
                values = found->second;
                foundDomain = true;
            }
        }
        frame.generalPurpose[0] =
            createDictionary(foundDomain ? std::move(values)
                                        : std::unordered_map<std::string, uint64_t>{});
        return core::Status::ok();
    }
    if (selector == "removeVolatileDomainForName:") {
        std::string domain;
        if (defaultsKey(frame, frame.generalPurpose[2], domain)) {
            std::lock_guard lock(state().mutex);
            state().persistentDomains.erase(domain);
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "volatileDomainNames" ||
        selector == "persistentDomainNames") {
        std::vector<std::string> domains;
        {
            std::lock_guard lock(state().mutex);
            domains.reserve(state().persistentDomains.size());
            for (const auto& [domain, values] : state().persistentDomains) {
                (void)values;
                domains.push_back(domain);
            }
        }
        std::vector<uint64_t> names;
        names.reserve(domains.size());
        for (const auto& domain : domains) {
            names.push_back(createString(domain));
        }
        frame.generalPurpose[0] = createArray(std::move(names));
        return core::Status::ok();
    }
    if (selector == "removeObjectForKey:inDomain:") {
        std::string domain;
        if (defaultsKey(frame, frame.generalPurpose[2], key) &&
            defaultsKey(frame, frame.generalPurpose[3], domain)) {
            std::lock_guard lock(state().mutex);
            const auto foundDomain = state().persistentDomains.find(domain);
            if (foundDomain != state().persistentDomains.end()) {
                foundDomain->second.erase(key);
            }
        }
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }

    handled = false;
    return core::Status::ok();
}

}  // namespace

core::Status win32FoundationInvokeGuestFunction(
    uint64_t function, const std::array<uint64_t, 8>& arguments,
    size_t argumentCount, uint64_t& result) {
    return invokeFoundationGuestFunction(function, arguments, argumentCount,
                                         result);
}

core::Status win32FoundationInvokeGuestBlock(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t block,
    const std::array<uint64_t, 8>& userArguments, size_t userArgumentCount,
    uint64_t& result) {
    return invokeFoundationGuestBlock(frame, block, userArguments,
                                      userArgumentCount, result);
}

uint64_t win32FoundationStringConstant(std::string_view text) {
    return createString(std::string(text));
}

bool win32FoundationErrorInfo(uint64_t token, std::string& domain,
                              int64_t& code, uint64_t& userInfo) {
    if (token == 0) return false;
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(token);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Error) {
        return false;
    }
    domain = found->second.text;
    code = found->second.integerValue;
    userInfo = found->second.associatedToken;
    return true;
}

uint64_t win32FoundationCreateNumberObject(std::string_view text) {
    return createNumberObject(std::string(text));
}

namespace {

// Exact values of the Foundation NSString constants that the Darwin
// Foundation ABI exports as data. A constant's value is not derivable from
// its name: NSLocaleCurrencyCode is "currency", NSURLErrorKey is "NSURL" and
// NSHelpAnchorErrorKey is "NSHelpAnchor". The values come from Apple's
// swift-corelibs-foundation (URLResourceKey.swift, NSLocale.swift,
// NSCalendar.swift, NSURLError.swift and NSError.swift); the KVO change keys
// match GNUstep libs-base Source/externs.m, which mirrors the Darwin ABI.
constexpr std::pair<std::string_view, std::string_view>
    kFoundationStringConstants[] = {
    {"NSCalendarIdentifierBuddhist", "buddhist"},
    {"NSCalendarIdentifierChinese", "chinese"},
    {"NSCalendarIdentifierCoptic", "coptic"},
    {"NSCalendarIdentifierEthiopicAmeteAlem", "ethiopic-amete-alem"},
    {"NSCalendarIdentifierEthiopicAmeteMihret", "ethiopic"},
    {"NSCalendarIdentifierGregorian", "gregorian"},
    {"NSCalendarIdentifierHebrew", "hebrew"},
    {"NSCalendarIdentifierIndian", "indian"},
    {"NSCalendarIdentifierIslamic", "islamic"},
    {"NSCalendarIdentifierIslamicCivil", "islamic-civil"},
    {"NSCalendarIdentifierISO8601", "iso8601"},
    {"NSCalendarIdentifierJapanese", "japanese"},
    {"NSCalendarIdentifierPersian", "persian"},
    {"NSCalendarIdentifierRepublicOfChina", "roc"},
    {"NSHelpAnchorErrorKey", "NSHelpAnchor"},
    {"NSKeyValueChangeIndexesKey", "indexes"},
    {"NSKeyValueChangeKindKey", "kind"},
    {"NSKeyValueChangeNewKey", "new"},
    {"NSKeyValueChangeNotificationIsPriorKey", "notificationIsPrior"},
    {"NSKeyValueChangeOldKey", "old"},
    {"NSLocaleAlternateQuotationBeginDelimiterKey", "kCFLocaleAlternateQuotationBeginDelimiterKey"},
    {"NSLocaleAlternateQuotationEndDelimiterKey", "kCFLocaleAlternateQuotationEndDelimiterKey"},
    {"NSLocaleCalendar", "kCFLocaleCalendarKey"},
    {"NSLocaleCollationIdentifier", "collation"},
    {"NSLocaleCollatorIdentifier", "kCFLocaleCollatorIdentifierKey"},
    {"NSLocaleCountryCode", "kCFLocaleCountryCodeKey"},
    {"NSLocaleCurrencyCode", "currency"},
    {"NSLocaleCurrencySymbol", "kCFLocaleCurrencySymbolKey"},
    {"NSLocaleDecimalSeparator", "kCFLocaleDecimalSeparatorKey"},
    {"NSLocaleExemplarCharacterSet", "kCFLocaleExemplarCharacterSetKey"},
    {"NSLocaleGroupingSeparator", "kCFLocaleGroupingSeparatorKey"},
    {"NSLocaleIdentifier", "kCFLocaleIdentifierKey"},
    {"NSLocaleLanguageCode", "kCFLocaleLanguageCodeKey"},
    {"NSLocaleQuotationBeginDelimiterKey", "kCFLocaleQuotationBeginDelimiterKey"},
    {"NSLocaleQuotationEndDelimiterKey", "kCFLocaleQuotationEndDelimiterKey"},
    {"NSLocaleScriptCode", "kCFLocaleScriptCodeKey"},
    {"NSLocaleUsesMetricSystem", "kCFLocaleUsesMetricSystemKey"},
    {"NSLocaleVariantCode", "kCFLocaleVariantCodeKey"},
    {"NSMachErrorDomain", "NSMachErrorDomain"},
    {"NSPOSIXErrorDomain", "NSPOSIXErrorDomain"},
    {"NSStringEncodingErrorKey", "NSStringEncodingErrorKey"},
    {"NSURLAttributeModificationDateKey", "NSURLAttributeModificationDateKey"},
    {"NSURLContentAccessDateKey", "NSURLContentAccessDateKey"},
    {"NSURLContentModificationDateKey", "NSURLContentModificationDateKey"},
    {"NSURLCreationDateKey", "NSURLCreationDateKey"},
    {"NSURLErrorDomain", "NSURLErrorDomain"},
    {"NSURLErrorFailingURLErrorKey", "NSErrorFailingURLKey"},
    {"NSURLErrorFailingURLPeerTrustErrorKey", "NSURLErrorFailingURLPeerTrustErrorKey"},
    {"NSURLErrorFailingURLStringErrorKey", "NSErrorFailingURLStringKey"},
    {"NSURLErrorKey", "NSURL"},
    {"NSURLFileAllocatedSizeKey", "NSURLFileAllocatedSizeKey"},
    {"NSURLFileResourceIdentifierKey", "NSURLFileResourceIdentifierKey"},
    {"NSURLFileResourceTypeKey", "NSURLFileResourceTypeKey"},
    {"NSURLFileSecurityKey", "NSURLFileSecurityKey"},
    {"NSURLFileSizeKey", "NSURLFileSizeKey"},
    {"NSURLHasHiddenExtensionKey", "NSURLHasHiddenExtensionKey"},
    {"NSURLIsAliasFileKey", "NSURLIsAliasFileKey"},
    {"NSURLIsDirectoryKey", "NSURLIsDirectoryKey"},
    {"NSURLIsExcludedFromBackupKey", "NSURLIsExcludedFromBackupKey"},
    {"NSURLIsExecutableKey", "NSURLIsExecutableKey"},
    {"NSURLIsHiddenKey", "NSURLIsHiddenKey"},
    {"NSURLIsMountTriggerKey", "NSURLIsMountTriggerKey"},
    {"NSURLIsPackageKey", "NSURLIsPackageKey"},
    {"NSURLIsReadableKey", "NSURLIsReadableKey"},
    {"NSURLIsRegularFileKey", "NSURLIsRegularFileKey"},
    {"NSURLIsSymbolicLinkKey", "NSURLIsSymbolicLinkKey"},
    {"NSURLIsSystemImmutableKey", "NSURLIsSystemImmutableKey"},
    {"NSURLIsUbiquitousItemKey", "NSURLIsUbiquitousItemKey"},
    {"NSURLIsUserImmutableKey", "NSURLIsUserImmutableKey"},
    {"NSURLIsVolumeKey", "NSURLIsVolumeKey"},
    {"NSURLIsWritableKey", "NSURLIsWritableKey"},
    {"NSURLLabelNumberKey", "NSURLLabelNumberKey"},
    {"NSURLLinkCountKey", "NSURLLinkCountKey"},
    {"NSURLLocalizedLabelKey", "NSURLLocalizedLabelKey"},
    {"NSURLLocalizedNameKey", "NSURLLocalizedNameKey"},
    {"NSURLLocalizedTypeDescriptionKey", "NSURLLocalizedTypeDescriptionKey"},
    {"NSURLNameKey", "NSURLNameKey"},
    {"NSURLParentDirectoryURLKey", "NSURLParentDirectoryURLKey"},
    {"NSURLPathKey", "NSURLPathKey"},
    {"NSURLPreferredIOBlockSizeKey", "NSURLPreferredIOBlockSizeKey"},
    {"NSURLTotalFileAllocatedSizeKey", "NSURLTotalFileAllocatedSizeKey"},
    {"NSURLTotalFileSizeKey", "NSURLTotalFileSizeKey"},
    {"NSURLTypeIdentifierKey", "NSURLTypeIdentifierKey"},
    {"NSURLUbiquitousItemDownloadingErrorKey", "NSURLUbiquitousItemDownloadingErrorKey"},
    {"NSURLUbiquitousItemDownloadingStatusKey", "NSURLUbiquitousItemDownloadingStatusKey"},
    {"NSURLUbiquitousItemHasUnresolvedConflictsKey", "NSURLUbiquitousItemHasUnresolvedConflictsKey"},
    {"NSURLUbiquitousItemIsDownloadingKey", "NSURLUbiquitousItemIsDownloadingKey"},
    {"NSURLUbiquitousItemIsUploadedKey", "NSURLUbiquitousItemIsUploadedKey"},
    {"NSURLUbiquitousItemIsUploadingKey", "NSURLUbiquitousItemIsUploadingKey"},
    {"NSURLUbiquitousItemUploadingErrorKey", "NSURLUbiquitousItemUploadingErrorKey"},
    {"NSURLVolumeAvailableCapacityKey", "NSURLVolumeAvailableCapacityKey"},
    {"NSURLVolumeCreationDateKey", "NSURLVolumeCreationDateKey"},
    {"NSURLVolumeIdentifierKey", "NSURLVolumeIdentifierKey"},
    {"NSURLVolumeIsAutomountedKey", "NSURLVolumeIsAutomountedKey"},
    {"NSURLVolumeIsBrowsableKey", "NSURLVolumeIsBrowsableKey"},
    {"NSURLVolumeIsEjectableKey", "NSURLVolumeIsEjectableKey"},
    {"NSURLVolumeIsInternalKey", "NSURLVolumeIsInternalKey"},
    {"NSURLVolumeIsJournalingKey", "NSURLVolumeIsJournalingKey"},
    {"NSURLVolumeIsLocalKey", "NSURLVolumeIsLocalKey"},
    {"NSURLVolumeIsReadOnlyKey", "NSURLVolumeIsReadOnlyKey"},
    {"NSURLVolumeIsRemovableKey", "NSURLVolumeIsRemovableKey"},
    {"NSURLVolumeLocalizedFormatDescriptionKey", "NSURLVolumeLocalizedFormatDescriptionKey"},
    {"NSURLVolumeLocalizedNameKey", "NSURLVolumeLocalizedNameKey"},
    {"NSURLVolumeMaximumFileSizeKey", "NSURLVolumeMaximumFileSizeKey"},
    {"NSURLVolumeNameKey", "NSURLVolumeNameKey"},
    {"NSURLVolumeResourceCountKey", "NSURLVolumeResourceCountKey"},
    {"NSURLVolumeSupportsAdvisoryFileLockingKey", "NSURLVolumeSupportsAdvisoryFileLockingKey"},
    {"NSURLVolumeSupportsCasePreservedNamesKey", "NSURLVolumeSupportsCasePreservedNamesKey"},
    {"NSURLVolumeSupportsCaseSensitiveNamesKey", "NSURLVolumeSupportsCaseSensitiveNamesKey"},
    {"NSURLVolumeSupportsExtendedSecurityKey", "NSURLVolumeSupportsExtendedSecurityKey"},
    {"NSURLVolumeSupportsHardLinksKey", "NSURLVolumeSupportsHardLinksKey"},
    {"NSURLVolumeSupportsJournalingKey", "NSURLVolumeSupportsJournalingKey"},
    {"NSURLVolumeSupportsPersistentIDsKey", "NSURLVolumeSupportsPersistentIDsKey"},
    {"NSURLVolumeSupportsRenamingKey", "NSURLVolumeSupportsRenamingKey"},
    {"NSURLVolumeSupportsRootDirectoryDatesKey", "NSURLVolumeSupportsRootDirectoryDatesKey"},
    {"NSURLVolumeSupportsSparseFilesKey", "NSURLVolumeSupportsSparseFilesKey"},
    {"NSURLVolumeSupportsSymbolicLinksKey", "NSURLVolumeSupportsSymbolicLinksKey"},
    {"NSURLVolumeSupportsVolumeSizesKey", "NSURLVolumeSupportsVolumeSizesKey"},
    {"NSURLVolumeSupportsZeroRunsKey", "NSURLVolumeSupportsZeroRunsKey"},
    {"NSURLVolumeTotalCapacityKey", "NSURLVolumeTotalCapacityKey"},
    {"NSURLVolumeURLForRemountingKey", "NSURLVolumeURLForRemountingKey"},
    {"NSURLVolumeURLKey", "NSURLVolumeURLKey"},
    {"NSURLVolumeUUIDStringKey", "NSURLVolumeUUIDStringKey"},
    {"NSArgumentDomain", "NSArgumentDomain"},
    {"NSAverageKeyValueOperator", "@avg"},
    {"NSBundleDidLoadNotification", "NSBundleDidLoadNotification"},
    {"NSCountKeyValueOperator", "@count"},
    {"NSDebugDescriptionErrorKey", "NSDebugDescription"},
    {"NSDistinctUnionOfArraysKeyValueOperator", "@distinctUnionOfArrays"},
    {"NSDistinctUnionOfObjectsKeyValueOperator", "@distinctUnionOfObjects"},
    {"NSDistinctUnionOfSetsKeyValueOperator", "@distinctUnionOfSets"},
    {"NSExtensionPointName", "NSExtensionPointName"},
    {"NSFileAppendOnly", "NSFileAppendOnly"},
    {"NSFileBusy", "NSFileBusy"},
    {"NSFileCreationDate", "NSFileCreationDate"},
    {"NSFileDeviceIdentifier", "NSFileDeviceIdentifier"},
    {"NSFileExtensionHidden", "NSFileExtensionHidden"},
    {"NSFileGroupOwnerAccountID", "NSFileGroupOwnerAccountID"},
    {"NSFileGroupOwnerAccountName", "NSFileGroupOwnerAccountName"},
    {"NSFileHFSCreatorCode", "NSFileHFSCreatorCode"},
    {"NSFileHFSTypeCode", "NSFileHFSTypeCode"},
    {"NSFileHandleDataAvailableNotification", "NSFileHandleDataAvailableNotification"},
    {"NSFileHandleNotificationDataItem", "NSFileHandleNotificationDataItem"},
    {"NSFileHandleOperationException", "NSFileHandleOperationException"},
    {"NSFileHandleReadCompletionNotification", "NSFileHandleReadCompletionNotification"},
    {"NSFileModificationDate", "NSFileModificationDate"},
    {"NSFileOwnerAccountID", "NSFileOwnerAccountID"},
    {"NSFileOwnerAccountName", "NSFileOwnerAccountName"},
    {"NSFilePosixPermissions", "NSFilePosixPermissions"},
    {"NSFileReferenceCount", "NSFileReferenceCount"},
    {"NSFileSize", "NSFileSize"},
    {"NSFileSystemFileNumber", "NSFileSystemFileNumber"},
    {"NSFileSystemFreeNodes", "NSFileSystemFreeNodes"},
    {"NSFileSystemFreeSize", "NSFileSystemFreeSize"},
    {"NSFileSystemNodes", "NSFileSystemNodes"},
    {"NSFileSystemNumber", "NSFileSystemNumber"},
    {"NSFileSystemSize", "NSFileSystemSize"},
    {"NSFileType", "NSFileType"},
    {"NSFileTypeBlockSpecial", "NSFileTypeBlockSpecial"},
    {"NSFileTypeCharacterSpecial", "NSFileTypeCharacterSpecial"},
    {"NSFileTypeDirectory", "NSFileTypeDirectory"},
    {"NSFileTypeRegular", "NSFileTypeRegular"},
    {"NSFileTypeSocket", "NSFileTypeSocket"},
    {"NSFileTypeSymbolicLink", "NSFileTypeSymbolicLink"},
    {"NSFileTypeUnknown", "NSFileTypeUnknown"},
    {"NSKeyedArchiveRootObjectKey", "root"},
    {"NSLinguisticTagConjunction", "NSLinguisticTagConjunction"},
    {"NSLinguisticTagDeterminer", "NSLinguisticTagDeterminer"},
    {"NSLinguisticTagInterjection", "NSLinguisticTagInterjection"},
    {"NSLinguisticTagNumber", "NSLinguisticTagNumber"},
    {"NSLinguisticTagParticle", "NSLinguisticTagParticle"},
    {"NSLinguisticTagPreposition", "NSLinguisticTagPreposition"},
    {"NSLinguisticTagSchemeLemma", "NSLinguisticTagSchemeLemma"},
    {"NSLinguisticTagSchemeLexicalClass", "NSLinguisticTagSchemeLexicalClass"},
    {"NSLocalizedFailureErrorKey", "NSLocalizedFailure"},
    {"NSMaximumKeyValueOperator", "@max"},
    {"NSMetadataQueryDidFinishGatheringNotification", "NSMetadataQueryDidFinishGatheringNotification"},
    {"NSMetadataQueryLocalComputerScope", "NSMetadataQueryLocalComputerScope"},
    {"NSMinimumKeyValueOperator", "@min"},
    {"NSMultipleUnderlyingErrorsKey", "NSMultipleUnderlyingErrors"},
    {"NSOSStatusErrorDomain", "NSOSStatusErrorDomain"},
    {"NSObjectNotAvailableException", "NSObjectNotAvailableException"},
    {"NSPortDidBecomeInvalidNotification", "NSPortDidBecomeInvalidNotification"},
    {"NSProgressFileOperationKindDownloading", "NSProgressFileOperationKindDownloading"},
    {"NSProgressFileOperationKindKey", "NSProgressFileOperationKindKey"},
    {"NSProgressKindFile", "NSProgressKindFile"},
    {"NSRegistrationDomain", "NSRegistrationDomain"},
    {"NSSumKeyValueOperator", "@sum"},
    {"NSURLAuthenticationMethodServerTrust", "NSURLAuthenticationMethodServerTrust"},
    {"NSURLFileScheme", "file"},
    {"NSURLProtectionSpaceHTTPS", "https"},
    {"NSUndoManagerWillRedoChangeNotification", "NSUndoManagerWillRedoChangeNotification"},
    {"NSUndoManagerWillUndoChangeNotification", "NSUndoManagerWillUndoChangeNotification"},
    {"NSUnionOfArraysKeyValueOperator", "@unionOfArrays"},
    {"NSUnionOfObjectsKeyValueOperator", "@unionOfObjects"},
    {"NSUnionOfSetsKeyValueOperator", "@unionOfSets"},
};

/// A data import resolves to the address of the exported variable, not to the
/// object itself, so every constant needs one stable pointer-sized slot.
struct DataSlotState {
    std::mutex mutex;
    std::unordered_map<std::string, uint64_t> slots;
};

DataSlotState& dataSlotState() {
    static DataSlotState value;
    return value;
}

uint64_t allocateDataBlockLocked(size_t size, size_t alignment = 16) {
    auto& value = state();
    const size_t aligned = (value.dataArenaOffset + alignment - 1U) &
                           ~(alignment - 1U);
    if (aligned > value.dataArena.size() ||
        size > value.dataArena.size() - aligned) {
        return 0;
    }
    auto* pointer = value.dataArena.data() + aligned;
    std::memset(pointer, 0, size);
    value.dataArenaOffset = aligned + size;
    return reinterpret_cast<uint64_t>(pointer);
}

uint64_t allocateDataSlot(std::string_view symbol, uint64_t value) {
    auto& slots = dataSlotState();
    std::lock_guard lock(slots.mutex);
    if (const auto existing = slots.slots.find(std::string(symbol));
        existing != slots.slots.end()) {
        return existing->second;
    }
    uint64_t address = 0;
    {
        std::lock_guard stateLock(state().mutex);
        address = allocateDataBlockLocked(8);
        if (address != 0) {
            std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
        }
    }
    if (address == 0) return 0;
    slots.slots.emplace(std::string(symbol), address);
    return address;
}

uint64_t allocateNamedDataBlock(std::string_view symbol, size_t size) {
    auto& slots = dataSlotState();
    std::lock_guard lock(slots.mutex);
    if (const auto existing = slots.slots.find(std::string(symbol));
        existing != slots.slots.end()) {
        return existing->second;
    }
    uint64_t address = 0;
    {
        std::lock_guard stateLock(state().mutex);
        address = allocateDataBlockLocked(size);
    }
    if (address == 0) return 0;
    slots.slots.emplace(std::string(symbol), address);
    return address;
}

bool foundationStringConstantSlot(std::string_view symbol, uint64_t& address) {
    const auto found = std::find_if(
        std::begin(kFoundationStringConstants), std::end(kFoundationStringConstants),
        [&](const auto& entry) { return entry.first == symbol; });
    if (found == std::end(kFoundationStringConstants)) return false;
    const uint64_t object = createString(std::string(found->second));
    if (object == 0) return false;
    address = allocateDataSlot(symbol, object);
    return address != 0;
}

bool nullDataSlot(std::string_view symbol, uint64_t& address) {
    // NSDataDeallocatorFree/Unmap/VM are exported block objects, not
    // functions. A NULL slot keeps the image linkable; allocating NSData with
    // an explicit deallocator stays unsupported until host block trampolines
    // exist.
    constexpr std::string_view kSymbols[] = {
        "NSDataDeallocatorFree", "NSDataDeallocatorUnmap", "NSDataDeallocatorVM"};
    if (std::find(std::begin(kSymbols), std::end(kSymbols), symbol) ==
        std::end(kSymbols)) {
        return false;
    }
    address = allocateDataSlot(symbol, 0);
    return address != 0;
}

}  // namespace

bool win32FoundationDataSymbol(std::string_view symbolName,
                               uint64_t& guestAddress) {
    const auto symbol = bareSymbol(symbolName);
    if (foundationStringConstantSlot(symbol, guestAddress)) return true;
    if (nullDataSlot(symbol, guestAddress)) return true;
    if (symbol == "NSFoundationVersionNumber") {
        // Deprecated coarse version gate. Mosaic presents a modern Foundation
        // generation so guests take their current-OS paths.
        const uint64_t slot = allocateNamedDataBlock("NSFoundationVersionNumber", 8);
        if (slot == 0) return false;
        const double value = 2000.0;
        std::memcpy(reinterpret_cast<void*>(slot), &value, sizeof(value));
        guestAddress = slot;
        return true;
    }
    if (symbol == "NSZeroRect" || symbol == "NSEdgeInsetsZero") {
        const uint64_t block = allocateNamedDataBlock(symbol, 32);
        if (block == 0) return false;
        guestAddress = block;
        return true;
    }
    if (symbol == "NSZombieEnabled") {
        const uint64_t slot = allocateNamedDataBlock("NSZombieEnabled", 8);
        if (slot == 0) return false;
        guestAddress = slot;
        return true;
    }
    if (symbol == "NSObjectMapKeyCallBacks" ||
        symbol == "NSIntegerMapValueCallBacks" ||
        symbol == "NSOwnedPointerMapValueCallBacks") {
        const uint64_t block = allocateNamedDataBlock(symbol, 96);
        if (block == 0) return false;
        guestAddress = block;
        return true;
    }
    return false;
}

uint64_t win32FoundationExceptionTypeSlot(std::string_view className) {
    std::string key = "OBJC_EHTYPE_$_";
    key.append(className);
    const uint64_t block = allocateNamedDataBlock(key, 64);
    if (block != 0) {
        if (void* cls = objc::nativeClass(className); cls != nullptr) {
            std::memcpy(reinterpret_cast<void*>(block), &cls, sizeof(cls));
        }
    }
    return block;
}

uint64_t win32FoundationEmptyArray() {
    return createArray({});
}

uint64_t win32FoundationEmptyDictionary() {
    return createDictionary({});
}

Win32FoundationObjectCategory win32FoundationObjectCategory(
    uint64_t objectToken) noexcept {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(objectToken);
    if (found == state().objects.end()) {
        return Win32FoundationObjectCategory::None;
    }
    switch (found->second.kind) {
        case ObjectKind::String: return Win32FoundationObjectCategory::String;
        case ObjectKind::Array: return Win32FoundationObjectCategory::Array;
        case ObjectKind::Dictionary:
            return Win32FoundationObjectCategory::Dictionary;
        default: return Win32FoundationObjectCategory::Other;
    }
}

size_t win32FoundationArrayCount(uint64_t objectToken) noexcept {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(objectToken);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Array) {
        return 0;
    }
    return found->second.values.size();
}

bool win32FoundationArrayValue(uint64_t objectToken, size_t index,
                               uint64_t& out) noexcept {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(objectToken);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Array ||
        index >= found->second.values.size()) {
        return false;
    }
    out = found->second.values[index];
    return true;
}

bool win32FoundationDictionaryTextValue(uint64_t objectToken,
                                        std::string_view key,
                                        uint64_t& out) noexcept {
    std::lock_guard lock(state().mutex);
    const auto found = state().objects.find(objectToken);
    if (found == state().objects.end() ||
        found->second.kind != ObjectKind::Dictionary) {
        return false;
    }
    const auto value = found->second.keyedValues.find(std::string(key));
    if (value == found->second.keyedValues.end()) return false;
    out = value->second;
    return true;
}

namespace {

// Swift's String._bridgeToObjectiveCImpl returns either __SharedStringStorage
// or __StringStorage, which are Objective-C-visible Swift classes (not
// Foundation host objects). Their first word is the Swift class metadata;
// ASCII/immortal storage carries the code-unit count in the low 48 bits of
// countAndFlags with bit 63 set, and exposes contiguous UTF-8 bytes directly.
bool readSwiftNativeStringView(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t objectToken,
    std::string& out, uint64_t& utf8Address) {
    if (objectToken == 0) return false;
    uint64_t isa = 0;
    if (!readGuestScalar(frame, objectToken, isa) || isa == 0) return false;
    std::string className;
    if (!objc::windowsRuntimeClassName(isa, className)) return false;
    const bool shared =
        className.find("__SharedStringStorage") != std::string::npos;
    const bool storage =
        className.find("__StringStorage") != std::string::npos;
    if (!shared && !storage) return false;

    uint64_t countAndFlags = 0;
    if (!readGuestScalar(frame, objectToken + (shared ? 0x20U : 0x18U),
                         countAndFlags)) {
        return false;
    }
    if ((countAndFlags & (uint64_t{1} << 63)) == 0) return false;
    const uint64_t length = countAndFlags & 0x0000ffffffffffffULL;
    if (length > (1U << 24)) return false;

    uint64_t bytesAddress = objectToken + 0x20U;
    if (shared) {
        if (!readGuestScalar(frame, objectToken + 0x18U, bytesAddress) ||
            bytesAddress == 0) {
            return false;
        }
    }
    if (length != 0) {
        const auto* bytes = readableGuestBytes(
            frame, bytesAddress, static_cast<size_t>(length));
        if (bytes == nullptr) return false;
        out.assign(reinterpret_cast<const char*>(bytes),
                   static_cast<size_t>(length));
    } else {
        out.clear();
    }
    utf8Address = bytesAddress;
    return true;
}

}  // namespace

bool win32FoundationStringValue(
    const exec::AArch64GuestServiceCallFrame& frame,
    uint64_t objectToken, std::string& out) {
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(objectToken);
        if (found != state().objects.end() &&
            found->second.kind == ObjectKind::String) {
            out = found->second.text;
            return true;
        }
    }
    if (win32CoreFoundationCFStringValue(objectToken, out)) {
        return true;
    }
    uint64_t swiftUtf8Address = 0;
    if (readSwiftNativeStringView(frame, objectToken, out, swiftUtf8Address)) {
        return true;
    }
    {
        uint64_t hostClass = 0;
        if (objc::windowsHostObjectClass(objectToken, hostClass) &&
            state().nsStringClass != nullptr) {
            bool isStringSubclass = hostClass ==
                reinterpret_cast<uint64_t>(state().nsStringClass);
            uint64_t cursor = hostClass;
            for (unsigned depth = 0; !isStringSubclass && cursor != 0 &&
                                    depth < 128; ++depth) {
                const auto superclass = objc::windowsSuperclassToken(cursor);
                if (!superclass.has_value() || *superclass == 0 ||
                    *superclass == cursor) {
                    break;
                }
                cursor = *superclass;
                if (cursor == reinterpret_cast<uint64_t>(
                                  state().nsStringClass)) {
                    isStringSubclass = true;
                }
            }
            if (isStringSubclass) {
                for (const std::string_view name :
                     {"UTF8String", "fileSystemRepresentation"}) {
                    const uint64_t selector = objc::internSelector(name);
                    const auto method =
                        objc::resolveWindowsHostMethod(objectToken, selector);
                    if (!method.has_value()) continue;
                    uint64_t pointer = 0;
                    if (method->blockImplementation != 0) {
                        std::array<uint64_t, 8> userArguments{};
                        userArguments[0] = objectToken;
                        const auto status = invokeFoundationGuestBlock(
                            frame, method->blockImplementation, userArguments,
                            1, pointer);
                        if (!status) continue;
                    } else if (method->implementation != 0) {
                        std::array<uint64_t, 8> arguments{};
                        arguments[0] = objectToken;
                        arguments[1] = selector;
                        const auto status = invokeFoundationGuestFunction(
                            method->implementation, arguments, 2, pointer);
                        if (!status) continue;
                    } else {
                        continue;
                    }
                    if (readFoundationGuestCString(frame, pointer, out)) {
                        return true;
                    }
                }
            }
        }
    }
    {
        uint64_t guestIsa = 0;
        if (state().nsStringClass != nullptr &&
            readGuestScalar(frame, objectToken, guestIsa) && guestIsa != 0 &&
            isFoundationClassOrSubclass(
                guestIsa,
                reinterpret_cast<uint64_t>(state().nsStringClass))) {
            for (const std::string_view name :
                 {"UTF8String", "fileSystemRepresentation"}) {
                const uint64_t selector = objc::internSelector(name);
                const auto method = objc::resolveMethod(guestIsa, selector, false);
                if (!method.has_value() || method->implementation == 0 ||
                    method->blockImplementation != 0) {
                    continue;
                }
                std::array<uint64_t, 8> arguments{};
                arguments[0] = objectToken;
                arguments[1] = selector;
                uint64_t pointer = 0;
                const auto status = invokeFoundationGuestFunction(
                    method->implementation, arguments, 2, pointer);
                if (!status) continue;
                if (readFoundationGuestCString(frame, pointer, out)) {
                    return true;
                }
            }
        }
    }
    // Only genuine constant-string objects share the
    // {isa, flags, cString, length} layout. Arbitrary ObjC class/object
    // pointers can otherwise look like an empty constant string and make
    // distinct classes compare equal in collections.
    uint64_t isa = 0;
    if (!readGuestScalar(frame, objectToken, isa) || isa == 0) return false;
    bool constantStringClass = false;
    if (state().nsConstantStringClass != nullptr &&
        isa == reinterpret_cast<uint64_t>(state().nsConstantStringClass)) {
        constantStringClass = true;
    } else {
        std::string className;
        if (objc::windowsRuntimeClassName(isa, className)) {
            constantStringClass =
                className == "NSConstantString" ||
                className == "__NSCFConstantString" ||
                className == "__NSCFString" ||
                className == "__CFString" ||
                className.find("ConstantString") != std::string::npos;
        }
        if (traceFoundationPlugin()) {
            static int constantTraceCount = 0;
            if (constantTraceCount++ < 30) {
                std::fprintf(stderr, "[MosaicPlugin] constant string token=0x%llx isa=0x%llx expected=0x%llx class=%s matched=%d\n",
                             static_cast<unsigned long long>(objectToken),
                             static_cast<unsigned long long>(isa),
                             static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(
                                 state().nsConstantStringClass)),
                             className.c_str(), constantStringClass ? 1 : 0);
            }
        }
    }
    if (!constantStringClass) return false;
    const auto* header = readableGuestBytes(frame, objectToken, 32);
    if (header == nullptr) return false;
    uint64_t bytesAddress = 0;
    int64_t length = 0;
    std::memcpy(&bytesAddress, header + 16, sizeof(bytesAddress));
    std::memcpy(&length, header + 24, sizeof(length));
    if (bytesAddress == 0 || length < 0 || length > (1 << 20)) return false;
    const auto* bytes = readableGuestBytes(
        frame, bytesAddress, static_cast<size_t>(length));
    if (bytes == nullptr) return false;
    out.assign(reinterpret_cast<const char*>(bytes), static_cast<size_t>(length));
    return true;
}

void win32FoundationSetProcessName(std::string_view processName) {
    std::lock_guard lock(state().mutex);
    state().processName = processName.empty() ? "mosaic" : std::string(processName);
    state().processNameObject = 0;
    state().processEnvironment = 0;
}

void win32FoundationSetApplicationContext(std::string_view bundlePath,
                                          std::string_view executablePath,
                                          std::string_view bundleIdentifier) {
    std::lock_guard lock(state().mutex);
    state().bundlePath = normalizeFoundationPath(std::string(bundlePath));
    state().executablePath = normalizeFoundationPath(std::string(executablePath));
    state().bundleIdentifier = std::string(bundleIdentifier);
    state().mainBundle = 0;
    state().bundlesByPath.clear();
}

void win32FoundationSetGuestFunctionCallback(
    Win32FoundationGuestCallback callback) {
    std::lock_guard lock(gFoundationGuestCallbackMutex);
    gFoundationGuestCallback = std::move(callback);
}

core::Status win32FoundationPrepareHostClass(std::string_view className,
                                             void* hostClass) {
    if (hostClass == nullptr) return core::Status::ok();
    const auto addStub = [&](bool classMethod, std::string_view selector,
                             std::string_view types, bool returnSelf) {
        return objc::addWindowsHostMethodStub(
            hostClass, classMethod, objc::internSelector(selector), types,
            returnSelf);
    };
    if (className == "NSAppleEventManager") {
        auto status = addStub(false,
            "dispatchRawAppleEvent:withRawReply:handlerRefCon:",
            "v@:@@^v", false);
        if (!status) return status;
    } else if (className == "NSScriptCommand") {
        // IDEKit's scripting category swizzles the abstract Foundation
        // -executeCommand before installing its own implementation.
        auto status = addStub(false, "executeCommand", "@@:", false);
        if (!status) return status;
    } else if (className == "NSBundle") {
        auto status = addStub(true, "bundleForClass:", "@@:", true);
        if (!status) return status;
    } else if (className == "NSView") {
        auto status = addStub(true, "clipsToBounds", "c@:", false);
        if (!status) return status;
    } else if (className == "NSNotificationCenter") {
        for (const auto& [selector, types] : {
                 std::pair<std::string_view, std::string_view>{
                     "addObserver:selector:name:object:", "v@:@@@@"},
                 {"addObserverForName:object:queue:usingBlock:", "@@:@@@"},
                 {"removeObserver:", "v@:@"},
                 {"removeObserver:name:object:", "v@:@@@"},
                 {"postNotification:", "v@:@"},
                 {"postNotificationName:object:", "v@:@@"},
                 {"postNotificationName:object:userInfo:", "v@:@@@"}}) {
            auto status = addStub(false, selector, types, false);
            if (!status) return status;
        }
    }
    return core::Status::ok();
}

Win32FoundationRuntimeData win32FoundationRuntimeData() noexcept {
    auto& value = state();
    return {reinterpret_cast<uint64_t>(value.stringArena.data()),
            value.stringArena.size(),
            reinterpret_cast<uint64_t>(value.dataArena.data()),
            value.dataArena.size()};
}

bool allocateWin32FoundationObject(uint64_t classToken,
                                   uint64_t& objectToken) {
    objectToken = 0;
    const auto kind = classKind(classToken);
    if (!kind.has_value()) return false;

    if (*kind == ObjectKind::String)
        objectToken = createString(
            {}, classToken == reinterpret_cast<uint64_t>(state().nsMutableStringClass));
    else if (*kind == ObjectKind::Array)
        objectToken = createArray(
            {}, classToken == reinterpret_cast<uint64_t>(state().nsMutableArrayClass));
    else if (*kind == ObjectKind::Set) {
        const bool ordered =
            classToken == reinterpret_cast<uint64_t>(state().nsOrderedSetClass) ||
            classToken == reinterpret_cast<uint64_t>(state().nsMutableOrderedSetClass);
        const bool counted =
            classToken == reinterpret_cast<uint64_t>(state().nsCountedSetClass);
        objectToken = createSet({},
            counted ||
                classToken == reinterpret_cast<uint64_t>(state().nsMutableSetClass) ||
                classToken == reinterpret_cast<uint64_t>(state().nsMutableOrderedSetClass),
            ordered, counted);
    }
    else if (*kind == ObjectKind::Dictionary) objectToken = createDictionary({});
    else if (*kind == ObjectKind::CharacterSet)
        objectToken = createCharacterSetObject({});
    else if (*kind == ObjectKind::Data) {
        bool mutableData =
            classToken == reinterpret_cast<uint64_t>(state().nsMutableDataClass);
        if (!mutableData) {
            std::string className;
            if (objc::windowsRuntimeClassName(classToken, className)) {
                mutableData =
                    className.find("MutableData") != std::string::npos;
            }
        }
        objectToken = createDataObject({}, mutableData);
    }
    else if (*kind == ObjectKind::OperationQueue)
        objectToken = createOperationQueueObject();
    else if (*kind == ObjectKind::Error) objectToken = createErrorObject({}, 0);
    else if (*kind == ObjectKind::IndexSet)
        objectToken = createIndexSet(
            {}, classToken == reinterpret_cast<uint64_t>(state().nsMutableIndexSetClass));
    else if (*kind == ObjectKind::MapTable) objectToken = createMapTable();
    else if (*kind == ObjectKind::Scanner) objectToken = createScannerObject({});
    else if (*kind == ObjectKind::Exception)
        objectToken = createExceptionObject({}, {}, 0);
    else if (*kind == ObjectKind::PropertyListSerialization) {
        void* object = objc::createWindowsHostObject(
            state().nsPropertyListSerializationClass);
        objectToken = reinterpret_cast<uint64_t>(object);
        if (objectToken != 0) {
            std::lock_guard lock(state().mutex);
            state().objects.emplace(
                objectToken,
                ObjectPayload{ObjectKind::PropertyListSerialization});
        }
    }
    else if (*kind == ObjectKind::Bundle) objectToken = createBundleObject({});
    else if (*kind == ObjectKind::URL) objectToken = createURLObject({});
    else if (*kind == ObjectKind::Number) objectToken = createNumberObject("0");
    else if (*kind == ObjectKind::Date) objectToken = createDateObject(currentUnixTimeSeconds());
    else if (*kind == ObjectKind::FileManager) {
        void* object = objc::createWindowsHostObject(
            state().nsFileManagerClass);
        objectToken = reinterpret_cast<uint64_t>(object);
        if (objectToken != 0) {
            std::lock_guard lock(state().mutex);
            state().objects.emplace(objectToken,
                                    ObjectPayload{ObjectKind::FileManager});
        }
    }
    else if (*kind == ObjectKind::Notification)
        objectToken = createNotificationObject({}, 0, 0);
    else if (*kind == ObjectKind::RunLoop)
        objectToken = createRunLoopObject();
    else if (*kind == ObjectKind::Timer)
        objectToken = createTimerObject(0.0, false, 0, 0, 0, 0);
    else if (*kind == ObjectKind::Locale)
        objectToken = createLocaleObject("en_US");
    else if (*kind == ObjectKind::DateFormatter)
        objectToken = createDateFormatterObject(false);
    else if (*kind == ObjectKind::ISO8601DateFormatter)
        objectToken = createDateFormatterObject(true);
    else if (*kind == ObjectKind::FileHandle)
        objectToken = createFileHandleObject({}, false);
    else if (*kind == ObjectKind::Null)
        objectToken = nullObject();
    else if (*kind == ObjectKind::PointerArray)
        objectToken = createPointerArrayObject();
    else if (*kind == ObjectKind::Coder)
        objectToken = createCoderObject(reinterpret_cast<void*>(classToken),
                                        classToken ==
                                            reinterpret_cast<uint64_t>(
                                                state().nsKeyedUnarchiverClass) ||
                                        classToken ==
                                            reinterpret_cast<uint64_t>(
                                                state().nsUnarchiverClass));
    else if (*kind == ObjectKind::DateComponents)
        objectToken = createDateComponentsObject();
    else if (*kind == ObjectKind::Calendar)
        objectToken = createCalendarObject();
    else if (*kind == ObjectKind::TimeZone)
        objectToken = createTimeZoneObject();
    else if (*kind == ObjectKind::URLComponents)
        objectToken = createURLComponentsObject();
    else if (*kind == ObjectKind::QueryItem)
        objectToken = createQueryItemObject({}, 0);
    else if (*kind == ObjectKind::Formatter)
        objectToken = createFormatterObject(reinterpret_cast<void*>(classToken));
    else if (*kind == ObjectKind::Progress)
        objectToken = createProgressObject();
    else if (*kind == ObjectKind::Task)
        objectToken = createTaskObject();
    else if (*kind == ObjectKind::Pipe)
        objectToken = createPipeObject();
    else if (*kind == ObjectKind::Stream)
        objectToken = createStreamObject(
            reinterpret_cast<void*>(classToken),
            classToken == reinterpret_cast<uint64_t>(state().nsInputStreamClass));
    else if (*kind == ObjectKind::XMLNode)
        objectToken = createXMLNodeObject(reinterpret_cast<void*>(classToken));
    else if (*kind == ObjectKind::XMLParser)
        objectToken = createKindTokenObject(
            reinterpret_cast<void*>(classToken), ObjectKind::XMLParser);
    else if (*kind == ObjectKind::URLRequest)
        objectToken = createURLRequestObject(
            reinterpret_cast<void*>(classToken));
    else if (*kind == ObjectKind::URLSession)
        objectToken = createKindTokenObject(
            reinterpret_cast<void*>(classToken), ObjectKind::URLSession);
    else if (*kind == ObjectKind::URLSessionConfiguration)
        objectToken = createKindTokenObject(
            reinterpret_cast<void*>(classToken),
            ObjectKind::URLSessionConfiguration);
    else if (*kind == ObjectKind::URLSessionTask)
        objectToken = createKindTokenObject(
            reinterpret_cast<void*>(classToken), ObjectKind::URLSessionTask);
    else if (*kind == ObjectKind::HTTPCookie)
        objectToken = createKindTokenObject(
            reinterpret_cast<void*>(classToken), ObjectKind::HTTPCookie);
    else if (*kind == ObjectKind::UndoManager)
        objectToken = createKindTokenObject(
            reinterpret_cast<void*>(classToken), ObjectKind::UndoManager);
    else if (*kind == ObjectKind::UUID)
        objectToken = createUUIDObject();
    else if (*kind == ObjectKind::SortDescriptor)
        objectToken = createSortDescriptorObject({}, true, objc::internSelector("compare:"));
    else if (*kind == ObjectKind::Predicate)
        objectToken = createPredicateObject({}, {});
    else if (*kind == ObjectKind::MethodSignature)
        objectToken = createMethodSignatureObject("@@:");
    else if (*kind == ObjectKind::Invocation)
        objectToken = createInvocationObject(0);
    else if (*kind == ObjectKind::HashTable)
        objectToken = createHashTableObject();
    else if (*kind == ObjectKind::Operation)
        objectToken = createOperationObject(false);
    else if (*kind == ObjectKind::Lock)
        objectToken = createLockObject(
            classToken == reinterpret_cast<uint64_t>(state().nsRecursiveLockClass));
    else if (*kind == ObjectKind::Condition)
        objectToken = createConditionObject();
    else if (*kind == ObjectKind::FileCoordinator)
        objectToken = createFileCoordinatorObject();
    else if (*kind == ObjectKind::FileWrapper)
        objectToken = createFileWrapperObject();
    else if (*kind == ObjectKind::ValueTransformer)
        objectToken = createValueTransformerObject();
    else if (*kind == ObjectKind::DirectoryEnumerator)
        objectToken = createDirectoryEnumeratorObject({}, {}, false);
    else if (*kind == ObjectKind::NotificationCenter ||
             *kind == ObjectKind::UserDefaults ||
             *kind == ObjectKind::ProcessInfo) {
        void* object = objc::createWindowsHostObject(
            reinterpret_cast<void*>(classToken));
        objectToken = reinterpret_cast<uint64_t>(object);
        if (objectToken != 0) {
            std::lock_guard lock(state().mutex);
            state().objects.emplace(objectToken, ObjectPayload{*kind});
        }
    } else {
        void* object = objc::createWindowsHostObject(
            reinterpret_cast<void*>(classToken));
        objectToken = reinterpret_cast<uint64_t>(object);
        if (objectToken != 0) {
            std::lock_guard lock(state().mutex);
            state().objects.emplace(objectToken, ObjectPayload{});
        }
    }
    return objectToken != 0;
}
bool readFoundationGuestCString(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    std::string& out) {
    out.clear();
    if (address == 0) return false;
    for (size_t index = 0; index < (1U << 20); ++index) {
        const auto* byte = readableGuestBytes(frame, address + index, 1);
        if (byte == nullptr) return false;
        if (*byte == 0) return true;
        out.push_back(static_cast<char>(*byte));
    }
    return false;
}

bool foundationTextForGuestStringObject(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    std::string& text, uint64_t* utf8Address) {
    if (win32FoundationStringValue(frame, receiver, text)) {
        if (utf8Address != nullptr) *utf8Address = 0;
        return true;
    }
    uint64_t hostClass = 0;
    if (!objc::windowsHostObjectClass(receiver, hostClass)) {
        uint64_t guestIsa = 0;
        if (!readGuestScalar(frame, receiver, guestIsa) || guestIsa == 0) {
            return false;
        }
        for (const std::string_view name :
             {"UTF8String", "fileSystemRepresentation"}) {
            const uint64_t selector = objc::internSelector(name);
            const auto method = objc::resolveMethod(guestIsa, selector, false);
            if (!method.has_value() || method->implementation == 0 ||
                method->blockImplementation != 0) {
                continue;
            }
            std::array<uint64_t, 8> arguments{};
            arguments[0] = receiver;
            arguments[1] = selector;
            uint64_t pointer = 0;
            const auto status = invokeFoundationGuestFunction(
                method->implementation, arguments, 2, pointer);
            if (!status) continue;
            if (readFoundationGuestCString(frame, pointer, text)) {
                if (utf8Address != nullptr) *utf8Address = pointer;
                return true;
            }
        }
        return false;
    }
    for (const std::string_view name : {"UTF8String", "fileSystemRepresentation"}) {
        const uint64_t selector = objc::internSelector(name);
        const auto method = objc::resolveWindowsHostMethod(receiver, selector);
        if (!method.has_value()) continue;
        uint64_t pointer = 0;
        if (method->blockImplementation != 0) {
            std::array<uint64_t, 8> userArguments{};
            userArguments[0] = receiver;
            const auto status = invokeFoundationGuestBlock(
                frame, method->blockImplementation, userArguments, 1, pointer);
            if (!status) continue;
        } else if (method->implementation != 0) {
            std::array<uint64_t, 8> arguments{};
            arguments[0] = receiver;
            arguments[1] = selector;
            const auto status = invokeFoundationGuestFunction(
                method->implementation, arguments, 2, pointer);
            if (!status) continue;
        } else {
            continue;
        }
        if (readFoundationGuestCString(frame, pointer, text)) {
            if (utf8Address != nullptr) *utf8Address = pointer;
            return true;
        }
    }
    return false;
}

bool isFoundationClassOrSubclass(uint64_t classToken, uint64_t targetHostClass) {
    for (unsigned depth = 0; classToken != 0 && depth < 128; ++depth) {
        if (classToken == targetHostClass) return true;
        const auto superclass = objc::windowsSuperclassToken(classToken);
        if (!superclass.has_value() || *superclass == 0 ||
            *superclass == classToken) {
            return false;
        }
        classToken = *superclass;
    }
    return false;
}

core::Status runFoundationOperation(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t operationToken) {
    ObjectPayload payload;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(operationToken);
        if (found == state().objects.end() ||
            found->second.kind != ObjectKind::Operation) {
            return core::Status::ok();
        }
        if (found->second.finished || found->second.executing) {
            return core::Status::ok();
        }
        found->second.executing = true;
        payload = found->second;
    }
    std::vector<uint64_t> blocks = payload.values;
    if (payload.blockToken != 0) blocks.insert(blocks.begin(), payload.blockToken);
    core::Status status = core::Status::ok();
    for (const uint64_t block : blocks) {
        {
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(operationToken);
            if (found != state().objects.end() &&
                found->second.cancelled) {
                break;
            }
        }
        if (block == 0) continue;
        uint64_t ignored = 0;
        status = invokeFoundationGuestBlock(frame, block, {}, 0, ignored);
        if (!status) break;
    }
    uint64_t completionBlock = 0;
    {
        std::lock_guard lock(state().mutex);
        if (const auto found = state().objects.find(operationToken);
            found != state().objects.end()) {
            found->second.executing = false;
            found->second.finished = true;
            completionBlock = found->second.completionBlock;
        }
    }
    if (status && completionBlock != 0) {
        uint64_t ignored = 0;
        const auto completionStatus = invokeFoundationGuestBlock(
            frame, completionBlock, {}, 0, ignored);
        if (!completionStatus) return completionStatus;
    }
    return status;
}

std::shared_ptr<std::recursive_mutex> foundationLockState(uint64_t token) {
    std::lock_guard lock(state().mutex);
    auto& entry = state().lockStates[token];
    if (!entry) entry = std::make_shared<std::recursive_mutex>();
    return entry;
}

std::shared_ptr<ConditionState> foundationConditionState(uint64_t token) {
    std::lock_guard lock(state().mutex);
    auto& entry = state().conditionStates[token];
    if (!entry) entry = std::make_shared<ConditionState>();
    return entry;
}

constexpr uint64_t kDCYear = 2;
constexpr uint64_t kDCMonth = 3;
constexpr uint64_t kDCDay = 4;
constexpr uint64_t kDCHour = 5;
constexpr uint64_t kDCMinute = 6;
constexpr uint64_t kDCSecond = 7;
constexpr uint64_t kDCNanosecond = 8;
constexpr uint64_t kDCWeekday = 9;
constexpr uint64_t kDCQuarter = 10;
constexpr uint64_t kDCWeekOfMonth = 11;
constexpr uint64_t kDCWeekOfYear = 12;
constexpr uint64_t kDCYearForWeekOfYear = 13;

uint64_t foundationDateComponentId(std::string_view name) {
    std::string lower(name);
    if (!lower.empty()) {
        lower[0] = static_cast<char>(std::tolower(
            static_cast<unsigned char>(lower[0])));
    }
    if (lower == "year") return kDCYear;
    if (lower == "month") return kDCMonth;
    if (lower == "day") return kDCDay;
    if (lower == "hour") return kDCHour;
    if (lower == "minute") return kDCMinute;
    if (lower == "second") return kDCSecond;
    if (lower == "nanosecond") return kDCNanosecond;
    if (lower == "weekday") return kDCWeekday;
    if (lower == "quarter") return kDCQuarter;
    if (lower == "weekOfMonth") return kDCWeekOfMonth;
    if (lower == "weekOfYear") return kDCWeekOfYear;
    if (lower == "yearForWeekOfYear") return kDCYearForWeekOfYear;
    return 0;
}

int64_t foundationDateComponent(const ObjectPayload& payload, uint64_t id) {
    const auto found = payload.objectCounts.find(id);
    return found == payload.objectCounts.end() ? 0 : found->second;
}

uint64_t foundationDateComponentsFromSeconds(double unixSeconds,
                                             uint64_t calendarToken) {
    if (!ensureClasses()) return 0;
    const double floored = std::floor(unixSeconds);
    std::time_t time = static_cast<std::time_t>(floored);
    std::tm tmValue{};
    gmtime_s(&tmValue, &time);
    ObjectPayload payload;
    payload.kind = ObjectKind::DateComponents;
    payload.associatedToken = calendarToken;
    payload.objectCounts[kDCYear] = tmValue.tm_year + 1900;
    payload.objectCounts[kDCMonth] = tmValue.tm_mon + 1;
    payload.objectCounts[kDCDay] = tmValue.tm_mday;
    payload.objectCounts[kDCHour] = tmValue.tm_hour;
    payload.objectCounts[kDCMinute] = tmValue.tm_min;
    payload.objectCounts[kDCSecond] = tmValue.tm_sec;
    payload.objectCounts[kDCNanosecond] = static_cast<int64_t>(
        (unixSeconds - floored) * 1000000000.0);
    payload.objectCounts[kDCWeekday] = tmValue.tm_wday + 1;
    payload.objectCounts[kDCQuarter] = (tmValue.tm_mon / 3) + 1;
    payload.objectCounts[kDCWeekOfYear] =
        (tmValue.tm_yday / 7) + 1;
    payload.objectCounts[kDCWeekOfMonth] =
        ((tmValue.tm_mday - 1) / 7) + 1;
    payload.objectCounts[kDCYearForWeekOfYear] = tmValue.tm_year + 1900;
    return createHostObjectWithPayload(state().nsDateComponentsClass,
                                       std::move(payload));
}

double foundationSecondsFromDateComponents(const ObjectPayload& payload) {
    std::tm tmValue{};
    tmValue.tm_year = static_cast<int>(
        foundationDateComponent(payload, kDCYear)) - 1900;
    tmValue.tm_mon = static_cast<int>(
        foundationDateComponent(payload, kDCMonth)) - 1;
    tmValue.tm_mday = static_cast<int>(
        foundationDateComponent(payload, kDCDay));
    if (tmValue.tm_mday == 0) tmValue.tm_mday = 1;
    tmValue.tm_hour = static_cast<int>(
        foundationDateComponent(payload, kDCHour));
    tmValue.tm_min = static_cast<int>(
        foundationDateComponent(payload, kDCMinute));
    tmValue.tm_sec = static_cast<int>(
        foundationDateComponent(payload, kDCSecond));
    const std::time_t seconds = _mkgmtime(&tmValue);
    double result = static_cast<double>(seconds);
    result += static_cast<double>(
        foundationDateComponent(payload, kDCNanosecond)) / 1000000000.0;
    return result;
}

core::Status dispatchExtendedFoundationMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver,
    const ObjectPayload& object, std::string_view selector, bool& handled) {
    handled = false;
    if (object.kind == ObjectKind::PointerArray) {
        handled = true;
        auto update = [&](auto&& mutator) {
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(receiver);
            if (found != state().objects.end() &&
                found->second.kind == ObjectKind::PointerArray) {
                mutator(found->second);
            }
        };
        if (selector == "init" || selector == "initWithOptions:" ||
            selector == "initWithPointerFunctions:" ||
            selector == "initWithOptions:capacity:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "count") {
            frame.generalPurpose[0] = object.values.size();
            return core::Status::ok();
        }
        if (selector == "pointerAtIndex:") {
            const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
            frame.generalPurpose[0] =
                index < object.values.size() ? object.values[index] : 0;
            return core::Status::ok();
        }
        if (selector == "addPointer:") {
            const uint64_t pointer = frame.generalPurpose[2];
            update([&](ObjectPayload& payload) {
                payload.values.push_back(pointer);
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "insertPointer:atIndex:") {
            const uint64_t pointer = frame.generalPurpose[2];
            const size_t index = static_cast<size_t>(frame.generalPurpose[3]);
            update([&](ObjectPayload& payload) {
                if (index <= payload.values.size()) {
                    payload.values.insert(
                        payload.values.begin() + static_cast<ptrdiff_t>(index),
                        pointer);
                }
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "replacePointerAtIndex:withPointer:") {
            const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
            const uint64_t pointer = frame.generalPurpose[3];
            update([&](ObjectPayload& payload) {
                if (index < payload.values.size()) payload.values[index] = pointer;
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "removePointerAtIndex:") {
            const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
            update([&](ObjectPayload& payload) {
                if (index < payload.values.size()) {
                    payload.values.erase(
                        payload.values.begin() + static_cast<ptrdiff_t>(index));
                }
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "compact") {
            update([](ObjectPayload& payload) {
                payload.values.erase(
                    std::remove(payload.values.begin(), payload.values.end(), 0),
                    payload.values.end());
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setCount:") {
            const size_t count = static_cast<size_t>(frame.generalPurpose[2]);
            if (count > (1U << 20)) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            update([&](ObjectPayload& payload) {
                payload.values.resize(count, 0);
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "allObjects" || selector == "array") {
            frame.generalPurpose[0] = createArray(object.values);
            return core::Status::ok();
        }
        if (selector == "pointerFunctions") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "copy" || selector == "copyWithZone:" ||
            selector == "mutableCopy" || selector == "mutableCopyWithZone:") {
            frame.generalPurpose[0] =
                createPointerArrayObject(object.values, object.valid);
            return core::Status::ok();
        }
        if (selector == "countByEnumeratingWithState:objects:count:") {
            return dispatchFastEnumeration(frame, object.values);
        }
        if (selector == "isEqual:") {
            bool equal = false;
            {
                std::lock_guard lock(state().mutex);
                const auto other = state().objects.find(frame.generalPurpose[2]);
                equal = other != state().objects.end() &&
                    other->second.kind == ObjectKind::PointerArray &&
                    other->second.values == object.values;
            }
            frame.generalPurpose[0] = equal ? 1U : 0U;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::UUID) {
        handled = true;
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithUUIDString:") {
            std::string text;
            std::array<uint8_t, 16> bytes{};
            if (frame.generalPurpose[2] == 0 ||
                !win32FoundationStringValue(frame, frame.generalPurpose[2], text) ||
                !parseUUIDString(text, bytes)) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            const std::string formatted = formatUUIDBytes(bytes);
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.valueBytes.assign(
                    reinterpret_cast<const char*>(bytes.data()), bytes.size());
                found->second.text = formatted;
                found->second.valid = true;
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithUUIDBytes:") {
            const auto* bytes = readableGuestBytes(frame, frame.generalPurpose[2], 16);
            if (bytes == nullptr) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            std::array<uint8_t, 16> data{};
            std::memcpy(data.data(), bytes, data.size());
            const std::string formatted = formatUUIDBytes(data);
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.valueBytes.assign(
                    reinterpret_cast<const char*>(data.data()), data.size());
                found->second.text = formatted;
                found->second.valid = true;
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "UUIDString" || selector == "description") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "getUUIDBytes:") {
            if (frame.generalPurpose[2] != 0 &&
                object.valueBytes.size() == 16) {
                auto* out = writableGuestBytes(frame, frame.generalPurpose[2], 16);
                if (out != nullptr) {
                    std::memcpy(out, object.valueBytes.data(), 16);
                }
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "isEqual:" || selector == "isEqualToString:") {
            std::string other;
            bool equal = false;
            if (frame.generalPurpose[2] == receiver) {
                equal = true;
            } else if (win32FoundationStringValue(
                           frame, frame.generalPurpose[2], other)) {
                equal = foundationPredicateCaseInsensitiveEquals(object.text, other);
            } else {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                equal = found != state().objects.end() &&
                    found->second.kind == ObjectKind::UUID &&
                    found->second.text == object.text;
            }
            frame.generalPurpose[0] = equal ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "hash") {
            uint64_t hash = 1469598103934665603ULL;
            for (const char ch : object.text) {
                hash ^= static_cast<unsigned char>(ch);
                hash *= 1099511628211ULL;
            }
            frame.generalPurpose[0] = hash;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::SortDescriptor) {
        handled = true;
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithKey:ascending:" ||
            selector == "initWithKey:ascending:selector:") {
            std::string key;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], key);
            const bool ascending = frame.generalPurpose[3] != 0;
            const uint64_t selectorToken =
                selector == "initWithKey:ascending:selector:"
                    ? frame.generalPurpose[4]
                    : objc::internSelector("compare:");
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(key);
                found->second.ascending = ascending;
                found->second.selectorToken = selectorToken;
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "key" || selector == "keyPath") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "ascending") {
            frame.generalPurpose[0] = object.ascending ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "selector") {
            frame.generalPurpose[0] = object.selectorToken;
            return core::Status::ok();
        }
        if (selector == "reversedSortDescriptor") {
            frame.generalPurpose[0] = createSortDescriptorObject(
                object.text, !object.ascending, object.selectorToken);
            return core::Status::ok();
        }
        if (selector == "compareObject:toObject:") {
            const int comparison = foundationCompareSortValues(
                frame, frame.generalPurpose[2], frame.generalPurpose[3],
                object.selectorToken);
            const int ordered = object.ascending ? comparison : -comparison;
            frame.generalPurpose[0] = static_cast<uint64_t>(
                static_cast<int64_t>(ordered));
            return core::Status::ok();
        }
        if (selector == "description") {
            frame.generalPurpose[0] = createString(
                "<NSSortDescriptor: " + object.text +
                (object.ascending ? ", ascending>" : ", descending>"));
            return core::Status::ok();
        }
        if (selector == "isEqual:") {
            bool equal = false;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                equal = found != state().objects.end() &&
                    found->second.kind == ObjectKind::SortDescriptor &&
                    found->second.text == object.text &&
                    found->second.ascending == object.ascending &&
                    found->second.selectorToken == object.selectorToken;
            }
            frame.generalPurpose[0] = equal ? 1U : 0U;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Predicate) {
        handled = true;
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:" || selector == "allowEvaluation" ||
            selector == "predicateWithSubstitutionVariables:") {
            if (selector == "predicateWithSubstitutionVariables:") {
                frame.generalPurpose[0] = receiver;
            } else {
                frame.generalPurpose[0] = receiver;
            }
            return core::Status::ok();
        }
        if (selector == "initWithFormat:" ||
            selector == "initWithFormat:argumentArray:" ||
            selector == "initWithFormat:arguments:") {
            std::string format;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], format);
            std::vector<uint64_t> arguments;
            if (selector == "initWithFormat:argumentArray:") {
                (void)copyArrayPayloadValues(frame.generalPurpose[3], arguments);
            } else if (selector == "initWithFormat:") {
                arguments = collectPredicateStackArguments(frame, format);
            }
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(format);
                found->second.values = std::move(arguments);
                found->second.blockToken = 0;
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "evaluateWithObject:" ||
            selector == "evaluateWithObject:substitutionVariables:") {
            frame.generalPurpose[0] =
                foundationEvaluatePredicate(frame, receiver,
                                            frame.generalPurpose[2]) ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "predicateFormat" || selector == "description") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "isEqual:") {
            bool equal = false;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                equal = found != state().objects.end() &&
                    found->second.kind == ObjectKind::Predicate &&
                    found->second.text == object.text &&
                    found->second.blockToken == object.blockToken;
            }
            frame.generalPurpose[0] = equal ? 1U : 0U;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::MethodSignature) {
        handled = true;
        const auto encodings = parseObjCTypeEncodings(object.text);
        if (selector == "numberOfArguments") {
            frame.generalPurpose[0] = object.integerValue;
            return core::Status::ok();
        }
        if (selector == "methodReturnType") {
            frame.generalPurpose[0] =
                allocateFoundationCString(object.valueType);
            return core::Status::ok();
        }
        if (selector == "methodReturnLength") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(static_cast<int64_t>(object.scalarValue));
            return core::Status::ok();
        }
        if (selector == "getArgumentTypeAtIndex:") {
            const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
            frame.generalPurpose[0] = index < encodings.size()
                ? allocateFoundationCString(encodings[index]) : 0;
            return core::Status::ok();
        }
        if (selector == "debugDescription" || selector == "description") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "isEqual:") {
            bool equal = false;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                equal = found != state().objects.end() &&
                    found->second.kind == ObjectKind::MethodSignature &&
                    found->second.text == object.text;
            }
            frame.generalPurpose[0] = equal ? 1U : 0U;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Invocation) {
        handled = true;
        if (selector == "init" || selector == "retainArguments" ||
            selector == "allowEvaluation" || selector == "invoke" ||
            selector == "invokeWithTarget:") {
            if (selector == "initWithMethodSignature:") {
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "init" || selector == "retainArguments" ||
                selector == "allowEvaluation") {
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "invoke" || selector == "invokeWithTarget:") {
                const uint64_t target = selector == "invokeWithTarget:"
                    ? frame.generalPurpose[2] : object.targetToken;
                const uint64_t invocationSelector = object.selectorToken;
                size_t argumentCount = 0;
                for (const auto& [key, value] : object.keyedValues) {
                    (void)value;
                    if (key.size() > 1 && key[0] == 'a') {
                        const size_t index = static_cast<size_t>(
                            std::strtoull(key.c_str() + 1, nullptr, 10));
                        if (index >= 2) argumentCount = std::max(argumentCount, index - 1);
                    }
                }
                if (object.invocationSignature != 0) {
                    std::lock_guard lock(state().mutex);
                    const auto signature = state().objects.find(object.invocationSignature);
                    if (signature != state().objects.end() &&
                        signature->second.kind == ObjectKind::MethodSignature) {
                        const size_t count = static_cast<size_t>(
                            signature->second.integerValue);
                        if (count > 2) argumentCount = count - 2;
                    }
                }
                std::array<uint64_t, 8> arguments{};
                for (size_t index = 0; index < argumentCount && index < 6; ++index) {
                    const auto found = object.keyedValues.find(
                        "a" + std::to_string(index + 2));
                    arguments[index] = found == object.keyedValues.end()
                        ? 0 : found->second;
                }
                uint64_t result = 0;
                auto status = invokeFoundationGuestSelector(
                    frame, target, invocationSelector, arguments,
                    argumentCount, result);
                if (!status) return status;
                {
                    std::lock_guard lock(state().mutex);
                    if (const auto found = state().objects.find(receiver);
                        found != state().objects.end()) {
                        found->second.keyedValues["ret"] = result;
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
        }
        if (selector == "initWithMethodSignature:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.invocationSignature = frame.generalPurpose[2];
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "methodSignature") {
            frame.generalPurpose[0] = object.invocationSignature;
            return core::Status::ok();
        }
        if (selector == "setTarget:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.targetToken = frame.generalPurpose[2];
            }
            return core::Status::ok();
        }
        if (selector == "target") {
            frame.generalPurpose[0] = object.targetToken;
            return core::Status::ok();
        }
        if (selector == "setSelector:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.selectorToken = frame.generalPurpose[2];
            }
            return core::Status::ok();
        }
        if (selector == "selector") {
            frame.generalPurpose[0] = object.selectorToken;
            return core::Status::ok();
        }
        if (selector == "setArgument:atIndex:") {
            const uint64_t pointer = frame.generalPurpose[2];
            const size_t index = static_cast<size_t>(frame.generalPurpose[3]);
            uint64_t value = 0;
            if (pointer != 0) {
                if (const auto* bytes = readableGuestBytes(frame, pointer, 8);
                    bytes != nullptr) {
                    std::memcpy(&value, bytes, sizeof(value));
                } else {
                    value = pointer;
                }
            }
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.keyedValues["a" + std::to_string(index)] = value;
            }
            return core::Status::ok();
        }
        if (selector == "getArgument:atIndex:") {
            const uint64_t pointer = frame.generalPurpose[2];
            const size_t index = static_cast<size_t>(frame.generalPurpose[3]);
            const auto found = object.keyedValues.find("a" + std::to_string(index));
            const uint64_t value =
                found == object.keyedValues.end() ? 0 : found->second;
            if (pointer != 0) {
                if (auto* bytes = writableGuestBytes(frame, pointer, 8);
                    bytes != nullptr) {
                    std::memcpy(bytes, &value, sizeof(value));
                }
            }
            return core::Status::ok();
        }
        if (selector == "setReturnValue:") {
            const uint64_t pointer = frame.generalPurpose[2];
            uint64_t value = 0;
            if (pointer != 0) {
                if (const auto* bytes = readableGuestBytes(frame, pointer, 8);
                    bytes != nullptr) {
                    std::memcpy(&value, bytes, sizeof(value));
                }
            }
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.keyedValues["ret"] = value;
            }
            return core::Status::ok();
        }
        if (selector == "getReturnValue:") {
            const uint64_t pointer = frame.generalPurpose[2];
            const auto found = object.keyedValues.find("ret");
            const uint64_t value =
                found == object.keyedValues.end() ? 0 : found->second;
            if (pointer != 0) {
                if (auto* bytes = writableGuestBytes(frame, pointer, 8);
                    bytes != nullptr) {
                    std::memcpy(bytes, &value, sizeof(value));
                }
            }
            return core::Status::ok();
        }
        if (selector == "argumentsRetained") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::HashTable) {
        handled = true;
        auto contains = [&](uint64_t candidate) {
            for (const uint64_t value : object.values) {
                if (value == candidate ||
                    foundationObjectsEqual(frame, value, candidate)) {
                    return true;
                }
            }
            return false;
        };
        if (selector == "init" || selector == "initWithOptions:capacity:" ||
            selector == "initWithPointerFunctions:capacity:" ||
            selector == "initWithPointerFunctions:") {
            if (selector == "initWithOptions:capacity:") {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(receiver);
                    found != state().objects.end()) {
                    found->second.integerValue =
                        static_cast<int64_t>(frame.generalPurpose[2]);
                }
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "count") {
            frame.generalPurpose[0] = object.values.size();
            return core::Status::ok();
        }
        if (selector == "addObject:") {
            const uint64_t candidate = frame.generalPurpose[2];
            if (!contains(candidate)) {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(receiver);
                    found != state().objects.end()) {
                    found->second.values.push_back(candidate);
                }
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "removeObject:") {
            const uint64_t candidate = frame.generalPurpose[2];
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                auto& values = found->second.values;
                values.erase(std::remove(values.begin(), values.end(), candidate),
                             values.end());
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "removeAllObjects") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.values.clear();
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "containsObject:") {
            frame.generalPurpose[0] =
                contains(frame.generalPurpose[2]) ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "member:") {
            uint64_t foundValue = 0;
            for (const uint64_t value : object.values) {
                if (value == frame.generalPurpose[2] ||
                    foundationObjectsEqual(frame, value, frame.generalPurpose[2])) {
                    foundValue = value;
                    break;
                }
            }
            frame.generalPurpose[0] = foundValue;
            return core::Status::ok();
        }
        if (selector == "anyObject") {
            frame.generalPurpose[0] =
                object.values.empty() ? 0 : object.values.front();
            return core::Status::ok();
        }
        if (selector == "allObjects") {
            frame.generalPurpose[0] = createArray(object.values);
            return core::Status::ok();
        }
        if (selector == "setRepresentation") {
            frame.generalPurpose[0] = createSet(object.values, false, false);
            return core::Status::ok();
        }
        if (selector == "objectEnumerator") {
            frame.generalPurpose[0] = createEnumeratorObject(object.values);
            return core::Status::ok();
        }
        if (selector == "countByEnumeratingWithState:objects:count:") {
            return dispatchFastEnumeration(frame, object.values);
        }
        if (selector == "enumerateObjectsUsingBlock:") {
            const uint64_t block = frame.generalPurpose[2];
            if (block != 0) {
                uint64_t* stop = acquireEnumerationStop();
                struct StopGuard {
                    uint64_t* slot;
                    ~StopGuard() { releaseEnumerationStop(slot); }
                } guard{stop};
                for (size_t index = 0; index < object.values.size(); ++index) {
                    std::array<uint64_t, 8> arguments{};
                    arguments[0] = object.values[index];
                    arguments[1] = index;
                    arguments[2] = reinterpret_cast<uint64_t>(stop);
                    uint64_t ignored = 0;
                    auto status = invokeFoundationGuestBlock(
                        frame, block, arguments, 3, ignored);
                    if (!status) return status;
                    if (stop == nullptr || *stop != 0) break;
                }
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "copy" || selector == "mutableCopy" ||
            selector == "copyWithZone:" || selector == "mutableCopyWithZone:") {
            frame.generalPurpose[0] = createHashTableObject();
            if (frame.generalPurpose[0] != 0) {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(frame.generalPurpose[0]);
                    found != state().objects.end()) {
                    found->second.values = object.values;
                }
            }
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Operation) {
        handled = true;
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "start" || selector == "main") {
            return runFoundationOperation(frame, receiver);
        }
        if (selector == "cancel") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.cancelled = true;
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "isCancelled") {
            frame.generalPurpose[0] = object.cancelled ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "isExecuting") {
            frame.generalPurpose[0] = object.executing ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "isFinished") {
            frame.generalPurpose[0] = object.finished ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "isReady") {
            frame.generalPurpose[0] = object.ready ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "isAsynchronous") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "waitUntilFinished") {
            if (!object.finished && !object.executing) {
                auto status = runFoundationOperation(frame, receiver);
                if (!status) return status;
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "completionBlock") {
            frame.generalPurpose[0] = object.completionBlock;
            return core::Status::ok();
        }
        if (selector == "setCompletionBlock:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.completionBlock = frame.generalPurpose[2];
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "addExecutionBlock:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.values.push_back(frame.generalPurpose[2]);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "addDependency:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.dependencies.push_back(frame.generalPurpose[2]);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "removeDependency:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                auto& deps = found->second.dependencies;
                deps.erase(std::remove(deps.begin(), deps.end(),
                                       frame.generalPurpose[2]),
                           deps.end());
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "dependencies") {
            frame.generalPurpose[0] = createArray(object.dependencies);
            return core::Status::ok();
        }
        if (selector == "name") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "setName:") {
            std::string name;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(name);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "queuePriority" || selector == "qualityOfService") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setQueuePriority:" ||
            selector == "setQualityOfService:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Lock) {
        handled = true;
        if (selector == "init") {
            (void)foundationLockState(receiver);
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "lock") {
            foundationLockState(receiver)->lock();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "unlock") {
            foundationLockState(receiver)->unlock();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "tryLock") {
            frame.generalPurpose[0] =
                foundationLockState(receiver)->try_lock() ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "lockBeforeDate:") {
            if (foundationLockState(receiver)->try_lock()) {
                frame.generalPurpose[0] = 1;
            } else {
                frame.generalPurpose[0] = 0;
            }
            return core::Status::ok();
        }
        if (selector == "setName:") {
            std::string name;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(name);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "name") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Condition) {
        handled = true;
        if (selector == "init") {
            (void)foundationConditionState(receiver);
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "lock") {
            foundationConditionState(receiver)->mutex.lock();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "unlock") {
            foundationConditionState(receiver)->mutex.unlock();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "tryLock") {
            frame.generalPurpose[0] =
                foundationConditionState(receiver)->mutex.try_lock() ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "lockBeforeDate:") {
            frame.generalPurpose[0] =
                foundationConditionState(receiver)->mutex.try_lock() ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "wait" || selector == "waitUntilDate:") {
            auto condition = foundationConditionState(receiver);
            std::unique_lock<std::recursive_mutex> lock(condition->mutex,
                                                        std::adopt_lock);
            const auto duration = selector == "waitUntilDate:"
                ? std::chrono::milliseconds(5)
                : std::chrono::milliseconds(1);
            condition->condition.wait_for(lock, duration);
            lock.release();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "signal") {
            foundationConditionState(receiver)->condition.notify_one();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "broadcast") {
            foundationConditionState(receiver)->condition.notify_all();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setName:") {
            std::string name;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(name);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "name") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::FileCoordinator) {
        handled = true;
        if (selector == "init" || selector == "initWithFilePresenter:" ||
            selector == "cancel" ||
            selector == "itemAtURL:willMoveToURL:" ||
            selector == "itemAtURL:didMoveToURL:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector ==
                "coordinateReadingItemAtURL:options:error:byAccessor:" ||
            selector ==
                "coordinateWritingItemAtURL:options:error:byAccessor:") {
            const uint64_t url = frame.generalPurpose[2];
            const uint64_t errorPointer = frame.generalPurpose[4];
            const uint64_t block = frame.generalPurpose[5];
            clearFoundationGuestErrorPointer(frame, errorPointer);
            frame.generalPurpose[0] = 0;
            if (block == 0) return core::Status::ok();
            std::array<uint64_t, 8> arguments{};
            arguments[0] = url;
            uint64_t ignored = 0;
            return invokeFoundationGuestBlock(frame, block, arguments, 1, ignored);
        }
        if (selector ==
                "coordinateReadingItemAtURL:options:writingItemAtURL:options:error:byAccessor:" ||
            selector ==
                "coordinateWritingItemAtURL:options:writingItemAtURL:options:error:byAccessor:") {
            const uint64_t firstURL = frame.generalPurpose[2];
            const uint64_t secondURL = frame.generalPurpose[4];
            const uint64_t errorPointer = frame.generalPurpose[6];
            const uint64_t block = frame.generalPurpose[7];
            clearFoundationGuestErrorPointer(frame, errorPointer);
            frame.generalPurpose[0] = 0;
            if (block == 0) return core::Status::ok();
            std::array<uint64_t, 8> arguments{};
            arguments[0] = firstURL;
            arguments[1] = secondURL;
            uint64_t ignored = 0;
            return invokeFoundationGuestBlock(frame, block, arguments, 2, ignored);
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::FileWrapper) {
        handled = true;
        auto loadFromURL = [&](uint64_t urlToken, uint64_t errorPointer) {
            std::string path = foundationPathArgument(frame, urlToken);
            std::string bytes;
            const bool ok = !path.empty() &&
                readFoundationFileData(path, bytes) == FoundationFileReadResult::Ok;
            if (!ok) {
                writeFoundationGuestErrorToken(frame, errorPointer, 260);
                return false;
            }
            clearFoundationGuestErrorPointer(frame, errorPointer);
            std::filesystem::path fsPath(hostPathForFoundationPath(path));
            std::string filename = fsPath.filename().generic_string();
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = filename;
                found->second.valueBytes = std::move(bytes);
                found->second.keyedValues["path"] = 0;
                found->second.stringValues = {path};
            }
            return true;
        };
        if (selector == "init") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithURL:options:error:" ||
            selector == "initWithContentsOfURL:options:error:") {
            const bool ok = loadFromURL(frame.generalPurpose[2],
                                        frame.generalPurpose[4]);
            frame.generalPurpose[0] = ok ? receiver : 0;
            return core::Status::ok();
        }
        if (selector == "readFromURL:options:error:") {
            frame.generalPurpose[0] =
                loadFromURL(frame.generalPurpose[2], frame.generalPurpose[4])
                    ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "writeToURL:options:originalContentsURL:error:") {
            const std::string path =
                foundationPathArgument(frame, frame.generalPurpose[2]);
            const uint64_t errorPointer = frame.generalPurpose[5];
            bool ok = false;
            if (!path.empty()) {
                std::ofstream stream(hostPathForFoundationPath(path),
                                     std::ios::binary | std::ios::trunc);
                if (stream) {
                    stream.write(object.valueBytes.data(),
                                 static_cast<std::streamsize>(object.valueBytes.size()));
                    ok = static_cast<bool>(stream);
                }
            }
            if (!ok) writeFoundationGuestErrorToken(frame, errorPointer, 513);
            else clearFoundationGuestErrorPointer(frame, errorPointer);
            frame.generalPurpose[0] = ok ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "regularFileContents") {
            frame.generalPurpose[0] = createDataObject(object.valueBytes);
            return core::Status::ok();
        }
        if (selector == "preferredFilename" || selector == "filename") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "setPreferredFilename:") {
            std::string name;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(name);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "fileWrappers") {
            frame.generalPurpose[0] = createDictionary({});
            return core::Status::ok();
        }
        if (selector == "fileAttributes") {
            frame.generalPurpose[0] = createDictionary({});
            return core::Status::ok();
        }
        if (selector == "symbolicLinkDestinationURL") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "serializedRepresentation") {
            frame.generalPurpose[0] = createDataObject(object.valueBytes);
            return core::Status::ok();
        }
        if (selector == "addFileWrapper:" || selector == "removeFileWrapper:" ||
            selector == "matchesContentsOfURL:" ||
            selector == "updateFromDiskContents:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Coder) {
        handled = true;
        const std::string archiveId =
            object.text.empty() ? newFoundationArchiveId() : object.text;
        auto storeField = [&](const std::string& key, uint64_t value) {
            std::lock_guard lock(state().mutex);
            state().archiveFields[archiveId][key] = value;
        };
        auto loadField = [&](const std::string& key) -> uint64_t {
            std::lock_guard lock(state().mutex);
            const auto fields = state().archiveFields.find(archiveId);
            if (fields != state().archiveFields.end()) {
                const auto found = fields->second.find(key);
                if (found != fields->second.end()) return found->second;
            }
            const auto root = state().archiveRoots.find(archiveId);
            return root == state().archiveRoots.end() ? 0 : root->second;
        };
        if (selector == "initForWritingWithMutableData:" ||
            selector == "initForReadingWithData:" ||
            selector == "initWithData:") {
            const bool reading = selector != "initForWritingWithMutableData:";
            std::string id = archiveId;
            if (reading) {
                const std::string fromData =
                    foundationArchiveIdFromPayload(frame, frame.generalPurpose[2]);
                if (!fromData.empty()) id = fromData;
            }
            {
                std::lock_guard lock(state().mutex);
                state().archiveFields.try_emplace(id);
                if (const auto found = state().objects.find(receiver);
                    found != state().objects.end()) {
                    found->second.text = id;
                    found->second.valid = reading;
                    found->second.pointerValue =
                        selector == "initForWritingWithMutableData:"
                            ? frame.generalPurpose[2] : 0;
                }
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "init") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = archiveId;
                state().archiveFields.try_emplace(archiveId);
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "encodeObject:forKey:" ||
            selector == "encodeConditionalObject:forKey:") {
            std::string key;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[3], key);
            if (!key.empty()) storeField(key, frame.generalPurpose[2]);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "encodeObject:" ||
            selector == "encodeRootObject:") {
            storeField("__root__", frame.generalPurpose[2]);
            std::lock_guard lock(state().mutex);
            state().archiveRoots[archiveId] = frame.generalPurpose[2];
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "encodeInteger:forKey:" ||
            selector == "encodeInt:forKey:" ||
            selector == "encodeInt32:forKey:" ||
            selector == "encodeInt64:forKey:" ||
            selector == "encodeBool:forKey:") {
            std::string key;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[3], key);
            if (!key.empty()) {
                const int64_t value = selector == "encodeBool:forKey:"
                    ? (frame.generalPurpose[2] != 0 ? 1 : 0)
                    : static_cast<int64_t>(frame.generalPurpose[2]);
                storeField(key, createNumberObject(std::to_string(value)));
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "encodeDouble:forKey:" ||
            selector == "encodeFloat:forKey:") {
            std::string key;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[3], key);
            if (!key.empty()) {
                storeField(key, createNumberObject(
                    formatFoundationValue(laneDouble(frame, 0))));
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "encodeBytes:length:forKey:") {
            std::string key;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[4], key);
            const uint64_t address = frame.generalPurpose[2];
            const size_t length =
                static_cast<size_t>(frame.generalPurpose[3]);
            if (!key.empty() && length <= (1U << 24)) {
                std::string bytes;
                if (length == 0) {
                    bytes.clear();
                } else if (const auto* data =
                               readableGuestBytes(frame, address, length);
                           data != nullptr) {
                    bytes.assign(reinterpret_cast<const char*>(data), length);
                }
                storeField(key, createDataObject(std::move(bytes)));
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "finishEncoding" || selector == "encodedData") {
            const std::string archived = "MOSAICARCH:" + archiveId;
            const uint64_t cstr = allocateFoundationCString(archived);
            uint64_t targetData = 0;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(receiver);
                    found != state().objects.end()) {
                    targetData = found->second.pointerValue;
                }
                if (targetData != 0) {
                    if (const auto data = state().objects.find(targetData);
                        data != state().objects.end() &&
                        data->second.kind == ObjectKind::Data) {
                        data->second.text = archived;
                        data->second.utf8Address = cstr;
                    }
                }
            }
            frame.generalPurpose[0] = selector == "encodedData"
                ? createDataObject(archived) : 0;
            return core::Status::ok();
        }
        if (selector == "decodeObjectForKey:" ||
            selector == "decodeObjectOfClass:forKey:" ||
            selector == "decodeObjectOfClasses:forKey:") {
            const uint64_t keyRegister =
                selector == "decodeObjectForKey:" ? 2 : 3;
            std::string key;
            (void)win32FoundationStringValue(
                frame, frame.generalPurpose[keyRegister], key);
            frame.generalPurpose[0] = key.empty() ? 0 : loadField(key);
            return core::Status::ok();
        }
        if (selector == "decodeObject") {
            frame.generalPurpose[0] = loadField("__root__");
            return core::Status::ok();
        }
        if (selector == "decodeIntegerForKey:" ||
            selector == "decodeIntForKey:" ||
            selector == "decodeInt32ForKey:" ||
            selector == "decodeInt64ForKey:" ||
            selector == "decodeBoolForKey:") {
            std::string key;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], key);
            const uint64_t token = key.empty() ? 0 : loadField(key);
            std::string text;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(token);
                    found != state().objects.end()) {
                    text = found->second.text;
                }
            }
            if (selector == "decodeBoolForKey:") {
                const bool truthy = text == "1" || text == "true" ||
                    text == "TRUE" || text == "YES";
                frame.generalPurpose[0] = truthy ? 1U : 0U;
            } else {
                int64_t value = 0;
                if (!text.empty()) {
                    char* end = nullptr;
                    value = std::strtoll(text.c_str(), &end, 10);
                } else if (token != 0 && token < (1ULL << 31)) {
                    value = static_cast<int64_t>(token);
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(value);
            }
            return core::Status::ok();
        }
        if (selector == "decodeDoubleForKey:" ||
            selector == "decodeFloatForKey:") {
            std::string key;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], key);
            const uint64_t token = key.empty() ? 0 : loadField(key);
            std::string text;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(token);
                    found != state().objects.end()) {
                    text = found->second.text;
                }
            }
            double value = 0.0;
            if (!text.empty()) value = std::strtod(text.c_str(), nullptr);
            setLaneDouble(frame, 0, value);
            return core::Status::ok();
        }
        if (selector == "decodeBytesForKey:returnedLength:") {
            std::string key;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], key);
            const uint64_t token = key.empty() ? 0 : loadField(key);
            uint64_t pointer = 0;
            uint64_t length = 0;
            std::string bytes;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(token);
                    found != state().objects.end()) {
                    bytes = found->second.text;
                    pointer = found->second.utf8Address;
                }
            }
            if (pointer == 0 && !bytes.empty()) {
                pointer = allocateFoundationCString(bytes);
            }
            length = bytes.size();
            if (frame.generalPurpose[3] != 0) {
                if (auto* out = writableGuestBytes(
                        frame, frame.generalPurpose[3], sizeof(length));
                    out != nullptr) {
                    std::memcpy(out, &length, sizeof(length));
                }
            }
            frame.generalPurpose[0] = pointer;
            return core::Status::ok();
        }
        if (selector == "containsValueForKey:") {
            std::string key;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], key);
            bool found = false;
            {
                std::lock_guard lock(state().mutex);
                const auto fields = state().archiveFields.find(archiveId);
                found = fields != state().archiveFields.end() &&
                    fields->second.find(key) != fields->second.end();
            }
            frame.generalPurpose[0] = found ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "finishDecoding" || selector == "versionForClassName:" ||
            selector == "decodeData" || selector == "decodeDouble" ||
            selector == "decodeInteger") {
            frame.generalPurpose[0] = 0;
            if (selector == "decodeDouble") setLaneDouble(frame, 0, 0.0);
            return core::Status::ok();
        }
        if (selector == "allowsKeyedCoding") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "requiresSecureCoding") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::DateComponents) {
        handled = true;
        auto updateComponent = [&](uint64_t id, int64_t value) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.objectCounts[id] = value;
            }
        };
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "setCalendar:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.associatedToken = frame.generalPurpose[2];
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "calendar") {
            frame.generalPurpose[0] = object.associatedToken;
            return core::Status::ok();
        }
        if (selector == "setTimeZone:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.targetToken = frame.generalPurpose[2];
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "timeZone") {
            frame.generalPurpose[0] = object.targetToken;
            return core::Status::ok();
        }
        if (selector == "isLeapMonth") {
            frame.generalPurpose[0] = object.valid ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "setLeapMonth:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.valid = frame.generalPurpose[2] != 0;
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setValue:forComponent:" ||
            selector == "valueForComponent:") {
            const uint64_t component =
                selector == "setValue:forComponent:"
                    ? frame.generalPurpose[3] : frame.generalPurpose[2];
            if (selector == "setValue:forComponent:") {
                updateComponent(component,
                                static_cast<int64_t>(frame.generalPurpose[2]));
                frame.generalPurpose[0] = 0;
            } else {
                frame.generalPurpose[0] = static_cast<uint64_t>(
                    foundationDateComponent(object, component));
            }
            return core::Status::ok();
        }
        if (selector == "date") {
            frame.generalPurpose[0] = createDateObject(
                foundationSecondsFromDateComponents(object));
            return core::Status::ok();
        }
        if (selector == "isValidDateInCalendar:" ||
            selector == "isValidDate") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "description") {
            frame.generalPurpose[0] = createString(
                "<NSDateComponents year=" +
                std::to_string(foundationDateComponent(object, kDCYear)) +
                " month=" +
                std::to_string(foundationDateComponent(object, kDCMonth)) +
                " day=" +
                std::to_string(foundationDateComponent(object, kDCDay)) + ">");
            return core::Status::ok();
        }
        if (selector == "isEqual:") {
            bool equal = false;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                equal = found != state().objects.end() &&
                    found->second.kind == ObjectKind::DateComponents &&
                    found->second.objectCounts == object.objectCounts;
            }
            frame.generalPurpose[0] = equal ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "zone" || selector == "setZone:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector.starts_with("set") && selector.ends_with(":")) {
            const std::string name =
                std::string(selector.substr(3, selector.size() - 4));
            const uint64_t id = foundationDateComponentId(name);
            if (id != 0) {
                updateComponent(id, static_cast<int64_t>(frame.generalPurpose[2]));
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
        }
        const uint64_t getterId = foundationDateComponentId(selector);
        if (getterId != 0) {
            frame.generalPurpose[0] = static_cast<uint64_t>(
                foundationDateComponent(object, getterId));
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Calendar) {
        handled = true;
        auto updateCount = [&](uint64_t id, int64_t value) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.objectCounts[id] = value;
            }
        };
        auto componentCount = [&](uint64_t id) -> int64_t {
            const auto found = object.objectCounts.find(id);
            return found == object.objectCounts.end() ? 0 : found->second;
        };
        auto valueFromDate = [&](double unixSeconds, uint64_t unit) -> uint64_t {
            const std::time_t time = static_cast<std::time_t>(
                std::floor(unixSeconds));
            std::tm tmValue{};
            gmtime_s(&tmValue, &time);
            if (unit & 0x04) return static_cast<uint64_t>(tmValue.tm_year + 1900);
            if (unit & 0x08) return static_cast<uint64_t>(tmValue.tm_mon + 1);
            if (unit & 0x10) return static_cast<uint64_t>(tmValue.tm_mday);
            if (unit & 0x20) return static_cast<uint64_t>(tmValue.tm_hour);
            if (unit & 0x40) return static_cast<uint64_t>(tmValue.tm_min);
            if (unit & 0x80) return static_cast<uint64_t>(tmValue.tm_sec);
            if (unit == 0x200 || unit == 512)
                return static_cast<uint64_t>(tmValue.tm_wday + 1);
            if (unit == 0x800 || unit == 2048)
                return static_cast<uint64_t>((tmValue.tm_mon / 3) + 1);
            if (unit == 0x1000 || unit == 0x2000 || unit == 4096 || unit == 8192)
                return static_cast<uint64_t>((tmValue.tm_yday / 7) + 1);
            if (unit == 0x400 || unit == 1024)
                return static_cast<uint64_t>(((tmValue.tm_mday - 1) / 7) + 1);
            return static_cast<uint64_t>(tmValue.tm_year + 1900);
        };
        auto applyDelta = [&](double baseSeconds,
                              const ObjectPayload& components) -> double {
            const std::time_t baseTime = static_cast<std::time_t>(
                std::floor(baseSeconds));
            std::tm tmValue{};
            gmtime_s(&tmValue, &baseTime);
            tmValue.tm_year += static_cast<int>(
                foundationDateComponent(components, kDCYear));
            tmValue.tm_mon += static_cast<int>(
                foundationDateComponent(components, kDCMonth));
            tmValue.tm_mday += static_cast<int>(
                foundationDateComponent(components, kDCDay));
            tmValue.tm_hour += static_cast<int>(
                foundationDateComponent(components, kDCHour));
            tmValue.tm_min += static_cast<int>(
                foundationDateComponent(components, kDCMinute));
            tmValue.tm_sec += static_cast<int>(
                foundationDateComponent(components, kDCSecond));
            return static_cast<double>(_mkgmtime(&tmValue));
        };
        auto dateFromComponentsPayload = [&](const ObjectPayload& components) {
            return foundationSecondsFromDateComponents(components);
        };
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithCalendarIdentifier:") {
            std::string identifier;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2],
                                             identifier);
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text =
                    identifier.empty() ? "gregorian" : identifier;
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "calendarIdentifier") {
            frame.generalPurpose[0] = createString(
                object.text.empty() ? "gregorian" : object.text);
            return core::Status::ok();
        }
        if (selector == "firstWeekday") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(componentCount(1));
            return core::Status::ok();
        }
        if (selector == "setFirstWeekday:") {
            updateCount(1, static_cast<int64_t>(frame.generalPurpose[2]));
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "minimumDaysInFirstWeek") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(componentCount(2));
            return core::Status::ok();
        }
        if (selector == "setMinimumDaysInFirstWeek:") {
            updateCount(2, static_cast<int64_t>(frame.generalPurpose[2]));
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "timeZone") {
            frame.generalPurpose[0] = object.targetToken != 0
                ? object.targetToken : createTimeZoneObject("GMT", 0);
            return core::Status::ok();
        }
        if (selector == "setTimeZone:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.targetToken = frame.generalPurpose[2];
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "locale") {
            frame.generalPurpose[0] = object.associatedToken != 0
                ? object.associatedToken : createLocaleObject("en_US");
            return core::Status::ok();
        }
        if (selector == "setLocale:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.associatedToken = frame.generalPurpose[2];
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "dateFromComponents:") {
            ObjectPayload components;
            bool foundComponents = false;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::DateComponents) {
                    components = found->second;
                    foundComponents = true;
                }
            }
            if (!foundComponents) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] =
                createDateObject(dateFromComponentsPayload(components));
            return core::Status::ok();
        }
        if (selector == "components:fromDate:" ||
            selector == "components:fromDate:toDate:options:") {
            const uint64_t unit = frame.generalPurpose[2];
            double seconds = 0.0;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[3]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Date) {
                    seconds = found->second.scalarValue;
                }
            }
            const std::time_t time = static_cast<std::time_t>(
                std::floor(seconds));
            std::tm tmValue{};
            gmtime_s(&tmValue, &time);
            ObjectPayload payload;
            payload.kind = ObjectKind::DateComponents;
            payload.associatedToken = receiver;
            if (unit == 0 || (unit & 0x04))
                payload.objectCounts[kDCYear] = tmValue.tm_year + 1900;
            if (unit == 0 || (unit & 0x08))
                payload.objectCounts[kDCMonth] = tmValue.tm_mon + 1;
            if (unit == 0 || (unit & 0x10))
                payload.objectCounts[kDCDay] = tmValue.tm_mday;
            if (unit == 0 || (unit & 0x20))
                payload.objectCounts[kDCHour] = tmValue.tm_hour;
            if (unit == 0 || (unit & 0x40))
                payload.objectCounts[kDCMinute] = tmValue.tm_min;
            if (unit == 0 || (unit & 0x80))
                payload.objectCounts[kDCSecond] = tmValue.tm_sec;
            if (unit == 0 || (unit & 0x200) || unit == 512)
                payload.objectCounts[kDCWeekday] = tmValue.tm_wday + 1;
            payload.objectCounts[kDCQuarter] = (tmValue.tm_mon / 3) + 1;
            payload.objectCounts[kDCWeekOfYear] = (tmValue.tm_yday / 7) + 1;
            payload.objectCounts[kDCWeekOfMonth] =
                ((tmValue.tm_mday - 1) / 7) + 1;
            payload.objectCounts[kDCYearForWeekOfYear] =
                tmValue.tm_year + 1900;
            frame.generalPurpose[0] = createHostObjectWithPayload(
                state().nsDateComponentsClass, std::move(payload));
            return core::Status::ok();
        }
        if (selector == "dateByAddingComponents:toDate:options:" ||
            selector == "dateByAddingUnit:value:toDate:options:") {
            const bool byUnit = selector == "dateByAddingUnit:value:toDate:options:";
            const uint64_t unit = frame.generalPurpose[2];
            const int64_t value = byUnit
                ? static_cast<int64_t>(frame.generalPurpose[3]) : 0;
            const uint64_t dateToken = byUnit
                ? frame.generalPurpose[4] : frame.generalPurpose[3];
            double baseSeconds = 0.0;
            ObjectPayload components;
            {
                std::lock_guard lock(state().mutex);
                const auto date = state().objects.find(dateToken);
                if (date != state().objects.end() &&
                    date->second.kind == ObjectKind::Date) {
                    baseSeconds = date->second.scalarValue;
                }
                if (!byUnit) {
                    const auto found = state().objects.find(frame.generalPurpose[2]);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::DateComponents) {
                        components = found->second;
                    }
                }
            }
            double result = baseSeconds;
            if (byUnit) {
                result = applyDelta(baseSeconds, [&]() {
                    ObjectPayload delta;
                    delta.kind = ObjectKind::DateComponents;
                    if (unit & 0x04) delta.objectCounts[kDCYear] = value;
                    if (unit & 0x08) delta.objectCounts[kDCMonth] = value;
                    if (unit & 0x10) delta.objectCounts[kDCDay] = value;
                    if (unit & 0x20) delta.objectCounts[kDCHour] = value;
                    if (unit & 0x40) delta.objectCounts[kDCMinute] = value;
                    if (unit & 0x80) delta.objectCounts[kDCSecond] = value;
                    if (unit == 256 || unit == 0x100)
                        delta.objectCounts[kDCDay] = value * 7;
                    return delta;
                }());
            } else {
                result = applyDelta(baseSeconds, components);
            }
            frame.generalPurpose[0] = createDateObject(result);
            return core::Status::ok();
        }
        if (selector == "component:fromDate:") {
            const uint64_t unit = frame.generalPurpose[2];
            double seconds = 0.0;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[3]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Date) {
                    seconds = found->second.scalarValue;
                }
            }
            frame.generalPurpose[0] = valueFromDate(seconds, unit);
            return core::Status::ok();
        }
        if (selector == "startOfDayForDate:") {
            double seconds = 0.0;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Date) {
                    seconds = found->second.scalarValue;
                }
            }
            const std::time_t time = static_cast<std::time_t>(
                std::floor(seconds));
            std::tm tmValue{};
            gmtime_s(&tmValue, &time);
            tmValue.tm_hour = 0;
            tmValue.tm_min = 0;
            tmValue.tm_sec = 0;
            frame.generalPurpose[0] = createDateObject(
                static_cast<double>(_mkgmtime(&tmValue)));
            return core::Status::ok();
        }
        if (selector == "isDate:inSameDayAsDate:" ||
            selector == "isDate:equalToDate:toUnitGranularity:") {
            auto readDate = [&](uint64_t token, std::tm& tmValue) {
                double seconds = 0.0;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(token);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::Date) {
                        seconds = found->second.scalarValue;
                    }
                }
                const std::time_t time = static_cast<std::time_t>(
                    std::floor(seconds));
                tmValue = {};
                gmtime_s(&tmValue, &time);
            };
            std::tm left{};
            std::tm right{};
            readDate(frame.generalPurpose[2], left);
            if (selector == "isDate:inSameDayAsDate:") {
                readDate(frame.generalPurpose[3], right);
                frame.generalPurpose[0] =
                    (left.tm_year == right.tm_year &&
                     left.tm_mon == right.tm_mon &&
                     left.tm_mday == right.tm_mday) ? 1U : 0U;
            } else {
                readDate(frame.generalPurpose[3], right);
                const uint64_t unit = frame.generalPurpose[4];
                bool equal = true;
                if (unit & 0x04) equal = equal && left.tm_year == right.tm_year;
                if (unit & 0x08) equal = equal && left.tm_mon == right.tm_mon;
                if (unit & 0x10) equal = equal && left.tm_mday == right.tm_mday;
                if (unit & 0x20) equal = equal && left.tm_hour == right.tm_hour;
                if (unit & 0x40) equal = equal && left.tm_min == right.tm_min;
                if (unit & 0x80) equal = equal && left.tm_sec == right.tm_sec;
                frame.generalPurpose[0] = equal ? 1U : 0U;
            }
            return core::Status::ok();
        }
        if (selector == "isDateInToday:" ||
            selector == "isDateInYesterday:" ||
            selector == "isDateInTomorrow:" ||
            selector == "isDateInWeekend:") {
            double seconds = 0.0;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Date) {
                    seconds = found->second.scalarValue;
                }
            }
            const auto utcDay = [](double value, std::tm& tmValue) {
                const std::time_t time = static_cast<std::time_t>(
                    std::floor(value));
                tmValue = {};
                gmtime_s(&tmValue, &time);
            };
            std::tm dateTm{};
            utcDay(seconds, dateTm);
            const double now = currentUnixTimeSeconds();
            bool matches = false;
            if (selector == "isDateInWeekend:") {
                matches = dateTm.tm_wday == 0 || dateTm.tm_wday == 6;
            } else {
                std::tm targetTm{};
                if (selector == "isDateInToday:") utcDay(now, targetTm);
                else if (selector == "isDateInYesterday:") utcDay(now - 86400.0, targetTm);
                else utcDay(now + 86400.0, targetTm);
                matches = dateTm.tm_year == targetTm.tm_year &&
                          dateTm.tm_mon == targetTm.tm_mon &&
                          dateTm.tm_mday == targetTm.tm_mday;
            }
            frame.generalPurpose[0] = matches ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "rangeOfUnit:inUnit:forDate:" ||
            selector == "maximumRangeOfUnit:" ||
            selector == "minimumRangeOfUnit:") {
            uint64_t location = 1;
            uint64_t length = 1;
            const uint64_t unit = frame.generalPurpose[2];
            if (selector == "rangeOfUnit:inUnit:forDate:") {
                const uint64_t unitIn = frame.generalPurpose[3];
                if ((unit & 0x10) && (unitIn & 0x08)) {
                    double seconds = 0.0;
                    {
                        std::lock_guard lock(state().mutex);
                        const auto found = state().objects.find(frame.generalPurpose[4]);
                        if (found != state().objects.end() &&
                            found->second.kind == ObjectKind::Date) {
                            seconds = found->second.scalarValue;
                        }
                    }
                    const std::time_t time = static_cast<std::time_t>(
                        std::floor(seconds));
                    std::tm tmValue{};
                    gmtime_s(&tmValue, &time);
                    static constexpr int kDays[12] = {
                        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
                    length = static_cast<uint64_t>(kDays[tmValue.tm_mon]);
                    const int year = tmValue.tm_year + 1900;
                    if (tmValue.tm_mon == 1 &&
                        ((year % 4 == 0 && year % 100 != 0) ||
                         year % 400 == 0)) {
                        length = 29;
                    }
                }
            } else if ((unit & 0x10) ||
                       (unit == 0x10)) {
                length = 31;
            }
            frame.generalPurpose[0] = location;
            frame.generalPurpose[1] = length;
            return core::Status::ok();
        }
        if (selector == "description") {
            frame.generalPurpose[0] = createString(
                "<NSCalendar: " + object.text + ">");
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::TimeZone) {
        handled = true;
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithName:" || selector == "initWithName:data:") {
            std::string name;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2],
                                             name);
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = name.empty() ? "GMT" : name;
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "name") {
            frame.generalPurpose[0] =
                createString(object.text.empty() ? "GMT" : object.text);
            return core::Status::ok();
        }
        if (selector == "abbreviation" ||
            selector == "abbreviationForDate:") {
            frame.generalPurpose[0] =
                createString(object.text.empty() ? "GMT" : object.text);
            return core::Status::ok();
        }
        if (selector == "secondsFromGMT" ||
            selector == "secondsFromGMTForDate:") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(object.integerValue);
            return core::Status::ok();
        }
        if (selector == "isDaylightSavingTime" ||
            selector == "isDaylightSavingTimeForDate:" ||
            selector == "nextDaylightSavingTimeTransition" ||
            selector == "nextDaylightSavingTimeTransitionAfterDate:" ||
            selector == "timeZoneData") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "description") {
            frame.generalPurpose[0] = createString(
                "<NSTimeZone: " + object.text + ">");
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::QueryItem) {
        handled = true;
        if (selector == "init") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithName:value:") {
            std::string name;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(name);
                found->second.pointerValue = frame.generalPurpose[3];
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "name") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "value") {
            frame.generalPurpose[0] = object.pointerValue;
            return core::Status::ok();
        }
        if (selector == "description") {
            std::string value;
            (void)win32FoundationStringValue(frame, object.pointerValue, value);
            frame.generalPurpose[0] =
                createString(object.text + "=" + value);
            return core::Status::ok();
        }
        if (selector == "isEqual:") {
            bool equal = false;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                equal = found != state().objects.end() &&
                    found->second.kind == ObjectKind::QueryItem &&
                    found->second.text == object.text &&
                    found->second.pointerValue == object.pointerValue;
            }
            frame.generalPurpose[0] = equal ? 1U : 0U;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::URLComponents) {
        handled = true;
        struct ParsedURL {
            std::string scheme;
            std::string user;
            std::string password;
            std::string host;
            std::string port;
            std::string path;
            std::string query;
            std::string fragment;
        };
        auto parse = [](const std::string& text) {
            ParsedURL parsed;
            std::string rest = text;
            const size_t fragmentPos = rest.find('#');
            if (fragmentPos != std::string::npos) {
                parsed.fragment = rest.substr(fragmentPos + 1);
                rest.erase(fragmentPos);
            }
            const size_t queryPos = rest.find('?');
            if (queryPos != std::string::npos) {
                parsed.query = rest.substr(queryPos + 1);
                rest.erase(queryPos);
            }
            const size_t schemePos = rest.find("://");
            if (schemePos != std::string::npos) {
                parsed.scheme = rest.substr(0, schemePos);
                rest.erase(0, schemePos + 3);
                const size_t slashPos = rest.find('/');
                std::string authority = slashPos == std::string::npos
                    ? rest : rest.substr(0, slashPos);
                if (slashPos != std::string::npos) {
                    parsed.path = rest.substr(slashPos);
                }
                const size_t atPos = authority.find('@');
                if (atPos != std::string::npos) {
                    std::string userInfo = authority.substr(0, atPos);
                    authority.erase(0, atPos + 1);
                    const size_t colonPos = userInfo.find(':');
                    if (colonPos == std::string::npos) {
                        parsed.user = userInfo;
                    } else {
                        parsed.user = userInfo.substr(0, colonPos);
                        parsed.password = userInfo.substr(colonPos + 1);
                    }
                }
                const size_t colonPos = authority.find(':');
                if (colonPos == std::string::npos) {
                    parsed.host = authority;
                } else {
                    parsed.host = authority.substr(0, colonPos);
                    parsed.port = authority.substr(colonPos + 1);
                }
            } else {
                parsed.path = rest;
            }
            return parsed;
        };
        auto rebuild = [](const ParsedURL& parsed) {
            std::string text;
            if (!parsed.scheme.empty()) {
                text += parsed.scheme + "://";
                if (!parsed.user.empty() || !parsed.password.empty()) {
                    text += parsed.user;
                    if (!parsed.password.empty()) text += ":" + parsed.password;
                    text += "@";
                }
                text += parsed.host;
                if (!parsed.port.empty()) text += ":" + parsed.port;
            }
            text += parsed.path;
            if (!parsed.query.empty()) text += "?" + parsed.query;
            if (!parsed.fragment.empty()) text += "#" + parsed.fragment;
            return text;
        };
        auto storeText = [&](std::string text) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(text);
            }
        };
        auto setPart = [&](auto&& mutator) {
            ParsedURL parsed = parse(object.text);
            mutator(parsed);
            storeText(rebuild(parsed));
        };
        if (selector == "init" ||
            selector == "initWithString:" ||
            selector == "initWithURL:resolvingAgainstBaseURL:") {
            if (selector == "initWithString:") {
                std::string text;
                (void)win32FoundationStringValue(frame, frame.generalPurpose[2],
                                                 text);
                storeText(std::move(text));
            } else if (selector == "initWithURL:resolvingAgainstBaseURL:") {
                storeText(foundationPathArgument(frame, frame.generalPurpose[2]));
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "string" || selector == "description") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "URL") {
            frame.generalPurpose[0] = createURLObject(object.text);
            return core::Status::ok();
        }
        if (selector == "scheme") {
            frame.generalPurpose[0] = createString(parse(object.text).scheme);
            return core::Status::ok();
        }
        if (selector == "host") {
            frame.generalPurpose[0] = createString(parse(object.text).host);
            return core::Status::ok();
        }
        if (selector == "path" || selector == "percentEncodedPath") {
            frame.generalPurpose[0] = createString(parse(object.text).path);
            return core::Status::ok();
        }
        if (selector == "query" || selector == "percentEncodedQuery") {
            frame.generalPurpose[0] = createString(parse(object.text).query);
            return core::Status::ok();
        }
        if (selector == "fragment" || selector == "percentEncodedFragment") {
            frame.generalPurpose[0] = createString(parse(object.text).fragment);
            return core::Status::ok();
        }
        if (selector == "user") {
            frame.generalPurpose[0] = createString(parse(object.text).user);
            return core::Status::ok();
        }
        if (selector == "password") {
            frame.generalPurpose[0] = createString(parse(object.text).password);
            return core::Status::ok();
        }
        if (selector == "port") {
            const std::string port = parse(object.text).port;
            frame.generalPurpose[0] = port.empty()
                ? 0 : createNumberObject(port);
            return core::Status::ok();
        }
        if (selector == "setScheme:") {
            std::string value;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], value);
            setPart([&](ParsedURL& parsed) { parsed.scheme = value; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setHost:") {
            std::string value;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], value);
            setPart([&](ParsedURL& parsed) { parsed.host = value; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setPath:" || selector == "setPercentEncodedPath:") {
            std::string value;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], value);
            setPart([&](ParsedURL& parsed) { parsed.path = value; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setQuery:" || selector == "setPercentEncodedQuery:") {
            std::string value;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], value);
            setPart([&](ParsedURL& parsed) { parsed.query = value; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setFragment:" ||
            selector == "setPercentEncodedFragment:") {
            std::string value;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], value);
            setPart([&](ParsedURL& parsed) { parsed.fragment = value; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setUser:") {
            std::string value;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], value);
            setPart([&](ParsedURL& parsed) { parsed.user = value; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setPassword:") {
            std::string value;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], value);
            setPart([&](ParsedURL& parsed) { parsed.password = value; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setPort:") {
            std::string value;
            if (frame.generalPurpose[2] != 0) {
                std::lock_guard lock(state().mutex);
                if (const auto found =
                        state().objects.find(frame.generalPurpose[2]);
                    found != state().objects.end()) {
                    value = found->second.text;
                }
            }
            setPart([&](ParsedURL& parsed) { parsed.port = value; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "queryItems" ||
            selector == "percentEncodedQueryItems") {
            const std::string query = parse(object.text).query;
            std::vector<uint64_t> items;
            if (!query.empty()) {
                size_t start = 0;
                while (start <= query.size()) {
                    const size_t amp = query.find('&', start);
                    const std::string pair = query.substr(
                        start, amp == std::string::npos
                            ? std::string::npos : amp - start);
                    if (!pair.empty()) {
                        const size_t eq = pair.find('=');
                        std::string name = eq == std::string::npos
                            ? pair : pair.substr(0, eq);
                        std::string value = eq == std::string::npos
                            ? std::string() : pair.substr(eq + 1);
                        if (const auto decoded = percentDecodeString(name)) {
                            name = *decoded;
                        }
                        if (const auto decoded = percentDecodeString(value)) {
                            value = *decoded;
                        }
                        items.push_back(createQueryItemObject(
                            std::move(name), createString(std::move(value))));
                    }
                    if (amp == std::string::npos) break;
                    start = amp + 1;
                }
            }
            frame.generalPurpose[0] = createArray(std::move(items));
            return core::Status::ok();
        }
        if (selector == "setQueryItems:" ||
            selector == "setPercentEncodedQueryItems:") {
            std::vector<uint64_t> items;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                if (found != state().objects.end() &&
                    (found->second.kind == ObjectKind::Array ||
                     found->second.kind == ObjectKind::Set)) {
                    items = found->second.values;
                }
            }
            std::string query;
            for (const uint64_t itemToken : items) {
                std::string name;
                uint64_t valueToken = 0;
                bool isQueryItem = false;
                {
                    std::lock_guard lock(state().mutex);
                    const auto found = state().objects.find(itemToken);
                    if (found != state().objects.end() &&
                        found->second.kind == ObjectKind::QueryItem) {
                        name = found->second.text;
                        valueToken = found->second.pointerValue;
                        isQueryItem = true;
                    }
                }
                std::string value;
                if (isQueryItem) {
                    (void)win32FoundationStringValue(frame, valueToken,
                                                     value);
                }
                if (!query.empty()) query += "&";
                query += name;
                if (!value.empty()) query += "=" + value;
            }
            setPart([&](ParsedURL& parsed) { parsed.query = query; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Formatter) {
        handled = true;
        auto countValue = [&](uint64_t key) -> int64_t {
            const auto found = object.objectCounts.find(key);
            return found == object.objectCounts.end() ? 0 : found->second;
        };
        auto updateCount = [&](uint64_t key, int64_t value) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.objectCounts[key] = value;
            }
        };
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "setNumberStyle:") {
            updateCount(1, static_cast<int64_t>(frame.generalPurpose[2]));
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "numberStyle") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(countValue(1));
            return core::Status::ok();
        }
        if (selector == "setMinimumIntegerDigits:") {
            updateCount(2, static_cast<int64_t>(frame.generalPurpose[2]));
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "minimumIntegerDigits") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(countValue(2));
            return core::Status::ok();
        }
        if (selector == "setMaximumFractionDigits:") {
            updateCount(3, static_cast<int64_t>(frame.generalPurpose[2]));
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "maximumFractionDigits") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(countValue(3));
            return core::Status::ok();
        }
        if (selector == "setMinimumFractionDigits:") {
            updateCount(4, static_cast<int64_t>(frame.generalPurpose[2]));
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "minimumFractionDigits") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(countValue(4));
            return core::Status::ok();
        }
        if (selector == "setUsesGroupingSeparator:") {
            updateCount(5, frame.generalPurpose[2] != 0 ? 1 : 0);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "usesGroupingSeparator") {
            frame.generalPurpose[0] =
                countValue(5) != 0 ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "setGroupingSeparator:" ||
            selector == "setDecimalSeparator:" ||
            selector == "setCurrencySymbol:" ||
            selector == "setPositiveFormat:" ||
            selector == "setNegativeFormat:" ||
            selector == "setLocale:" ||
            selector == "setTextAttributesForNegativeValues:" ||
            selector == "setTextAttributesForPositiveValues:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "groupingSeparator") {
            frame.generalPurpose[0] = createString(",");
            return core::Status::ok();
        }
        if (selector == "decimalSeparator") {
            frame.generalPurpose[0] = createString(".");
            return core::Status::ok();
        }
        if (selector == "currencySymbol") {
            frame.generalPurpose[0] = createString("$");
            return core::Status::ok();
        }
        if (selector == "allowsFloats") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "setAllowsFloats:" ||
            selector == "setAlwaysShowsDecimalSeparator:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "numberFromString:") {
            std::string text;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], text);
            std::string cleaned;
            for (const char ch : text) {
                if (std::isdigit(static_cast<unsigned char>(ch)) ||
                    ch == '.' || ch == '-' || ch == '+' || ch == 'e' ||
                    ch == 'E') {
                    cleaned.push_back(ch);
                }
            }
            if (cleaned.empty()) {
                frame.generalPurpose[0] = 0;
            } else {
                char* end = nullptr;
                const double value = std::strtod(cleaned.c_str(), &end);
                if (end == nullptr || *end != '\0') {
                    frame.generalPurpose[0] = 0;
                } else {
                    frame.generalPurpose[0] =
                        createNumberObject(cleaned);
                }
            }
            return core::Status::ok();
        }
        if (selector == "stringFromNumber:" ||
            selector == "stringForObjectValue:") {
            std::string text;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                if (found != state().objects.end()) {
                    text = found->second.text;
                }
            }
            if (text.empty()) {
                frame.generalPurpose[0] = createString(
                    std::to_string(frame.generalPurpose[2]));
            } else {
                char* end = nullptr;
                const double value = std::strtod(text.c_str(), &end);
                if (end != nullptr && *end == '\0') {
                    char buffer[64]{};
                    const int precision = static_cast<int>(
                        std::clamp<int64_t>(countValue(3), 0, 12));
                    std::snprintf(buffer, sizeof(buffer), "%.*f", precision,
                                  value);
                    text = buffer;
                }
                frame.generalPurpose[0] = createString(std::move(text));
            }
            return core::Status::ok();
        }
        if (selector == "getObjectValue:forString:errorDescription:") {
            std::string text;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[3], text);
            std::string cleaned;
            for (const char ch : text) {
                if (std::isdigit(static_cast<unsigned char>(ch)) ||
                    ch == '.' || ch == '-' || ch == '+') {
                    cleaned.push_back(ch);
                }
            }
            const uint64_t number = cleaned.empty()
                ? 0 : createNumberObject(cleaned);
            if (frame.generalPurpose[2] != 0 &&
                number != 0) {
                if (auto* out = writableGuestBytes(
                        frame, frame.generalPurpose[2], sizeof(number));
                    out != nullptr) {
                    std::memcpy(out, &number, sizeof(number));
                }
            }
            frame.generalPurpose[0] = number != 0 ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "stringFromByteCount:") {
            frame.generalPurpose[0] = createString(
                std::to_string(frame.generalPurpose[2]) + " bytes");
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Progress) {
        handled = true;
        auto update = [&](auto&& mutator) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                mutator(found->second);
            }
        };
        if (selector == "init" || selector == "initWithParent:userInfo:") {
            if (selector == "initWithParent:userInfo:") {
                update([&](ObjectPayload& payload) {
                    payload.associatedToken = frame.generalPurpose[3];
                });
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "totalUnitCount") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(object.integerValue);
            return core::Status::ok();
        }
        if (selector == "setTotalUnitCount:") {
            update([&](ObjectPayload& payload) {
                payload.integerValue =
                    static_cast<int64_t>(frame.generalPurpose[2]);
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "completedUnitCount") {
            frame.generalPurpose[0] =
                static_cast<uint64_t>(static_cast<int64_t>(object.scalarValue));
            return core::Status::ok();
        }
        if (selector == "setCompletedUnitCount:") {
            update([&](ObjectPayload& payload) {
                payload.scalarValue =
                    static_cast<double>(static_cast<int64_t>(
                        frame.generalPurpose[2]));
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "fractionCompleted") {
            double fraction = 0.0;
            if (object.integerValue > 0) {
                fraction = object.scalarValue /
                    static_cast<double>(object.integerValue);
            }
            setLaneDouble(frame, 0, std::clamp(fraction, 0.0, 1.0));
            return core::Status::ok();
        }
        if (selector == "localizedDescription") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "setLocalizedDescription:" ||
            selector == "setKind:") {
            std::string text;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], text);
            update([&](ObjectPayload& payload) {
                payload.text = std::move(text);
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "kind") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "isCancelled") {
            frame.generalPurpose[0] = object.cancelled ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "setCancelled:") {
            update([&](ObjectPayload& payload) {
                payload.cancelled = frame.generalPurpose[2] != 0;
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "cancel") {
            update([](ObjectPayload& payload) { payload.cancelled = true; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "isCancellable" || selector == "isPausable" ||
            selector == "isPaused" || selector == "isPublished") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setCancellable:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "pause" || selector == "resume" ||
            selector == "becomeCurrent" || selector == "resignCurrent" ||
            selector == "publish" || selector == "unpublish" ||
            selector == "addChild:withPendingUnitCount:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "userInfo") {
            frame.generalPurpose[0] = object.associatedToken;
            return core::Status::ok();
        }
        if (selector == "description") {
            frame.generalPurpose[0] = createString(
                "<NSProgress: " + std::to_string(object.scalarValue) + "/" +
                std::to_string(object.integerValue) + ">");
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Task) {
        handled = true;
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        auto update = [&](auto&& mutator) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                mutator(found->second);
            }
        };
        if (selector == "setLaunchPath:" ||
            selector == "setCurrentDirectoryPath:" ||
            selector == "setExecutableURL:") {
            std::string value;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], value);
            update([&](ObjectPayload& payload) {
                payload.text = std::move(value);
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "launchPath" || selector == "currentDirectoryPath") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "executableURL") {
            frame.generalPurpose[0] = createURLObject(object.text);
            return core::Status::ok();
        }
        if (selector == "setArguments:" || selector == "setEnvironment:") {
            std::vector<uint64_t> values;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                if (found != state().objects.end() &&
                    (found->second.kind == ObjectKind::Array ||
                     found->second.kind == ObjectKind::Set)) {
                    values = found->second.values;
                }
            }
            update([&](ObjectPayload& payload) {
                payload.values = std::move(values);
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "arguments" || selector == "environment") {
            frame.generalPurpose[0] = createArray(object.values);
            return core::Status::ok();
        }
        if (selector == "setStandardOutput:" ||
            selector == "setStandardError:" ||
            selector == "setStandardInput:") {
            update([&](ObjectPayload& payload) {
                payload.targetToken = frame.generalPurpose[2];
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "standardOutput" || selector == "standardError" ||
            selector == "standardInput") {
            frame.generalPurpose[0] = object.targetToken != 0
                ? object.targetToken : createPipeObject();
            return core::Status::ok();
        }
        if (selector == "launch") {
            update([](ObjectPayload& payload) { payload.valid = true; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "terminationStatus" ||
            selector == "terminationReason" ||
            selector == "processIdentifier" ||
            selector == "isRunning") {
            frame.generalPurpose[0] = selector == "terminationReason" ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "waitUntilExit" || selector == "interrupt" ||
            selector == "terminate" || selector == "suspend" ||
            selector == "resume") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Pipe) {
        handled = true;
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "fileHandleForReading" ||
            selector == "fileHandleForWriting") {
            frame.generalPurpose[0] = createFileHandleObject(
                {}, selector == "fileHandleForWriting");
            return core::Status::ok();
        }
        if (selector == "description") {
            frame.generalPurpose[0] = createString("<NSPipe>");
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::Stream) {
        handled = true;
        auto update = [&](auto&& mutator) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                mutator(found->second);
            }
        };
        if (selector == "init") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithData:") {
            std::string bytes;
            {
                std::lock_guard lock(state().mutex);
                const auto found = state().objects.find(frame.generalPurpose[2]);
                if (found != state().objects.end() &&
                    found->second.kind == ObjectKind::Data) {
                    bytes = found->second.text;
                }
            }
            update([&](ObjectPayload& payload) {
                payload.text = std::move(bytes);
                payload.fileOffset = 0;
                payload.integerValue = 1;
            });
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithFileAtPath:" ||
            selector == "initWithURL:") {
            const std::string path =
                foundationPathArgument(frame, frame.generalPurpose[2]);
            std::string bytes;
            if (readFoundationFileData(path, bytes) !=
                FoundationFileReadResult::Ok) {
                bytes.clear();
            }
            update([&](ObjectPayload& payload) {
                payload.text = std::move(bytes);
                payload.fileOffset = 0;
                payload.integerValue = 1;
            });
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "open") {
            update([](ObjectPayload& payload) { payload.integerValue = 1; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "close") {
            update([](ObjectPayload& payload) { payload.integerValue = 0; });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "streamStatus") {
            frame.generalPurpose[0] = object.integerValue != 0 ? 2U : 0U;
            return core::Status::ok();
        }
        if (selector == "hasBytesAvailable") {
            frame.generalPurpose[0] = object.valid &&
                object.fileOffset < object.text.size() ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "hasSpaceAvailable") {
            frame.generalPurpose[0] = !object.valid ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "read:maxLength:") {
            const uint64_t buffer = frame.generalPurpose[2];
            const size_t maximum =
                static_cast<size_t>(frame.generalPurpose[3]);
            if (!object.valid || object.fileOffset >= object.text.size() ||
                maximum == 0) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            const size_t count = std::min(
                maximum,
                static_cast<size_t>(object.text.size() - object.fileOffset));
            auto* out = writableGuestBytes(frame, buffer, count);
            if (out == nullptr) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            std::memcpy(out, object.text.data() + object.fileOffset, count);
            update([&](ObjectPayload& payload) {
                payload.fileOffset += count;
            });
            frame.generalPurpose[0] = count;
            return core::Status::ok();
        }
        if (selector == "write:maxLength:") {
            const uint64_t buffer = frame.generalPurpose[2];
            const size_t length =
                static_cast<size_t>(frame.generalPurpose[3]);
            if (length > (1U << 24)) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            std::string bytes;
            if (length != 0) {
                const auto* data =
                    readableGuestBytes(frame, buffer, length);
                if (data == nullptr) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                bytes.assign(reinterpret_cast<const char*>(data), length);
            }
            update([&](ObjectPayload& payload) {
                payload.text += bytes;
            });
            frame.generalPurpose[0] = length;
            return core::Status::ok();
        }
        if (selector == "propertyForKey:" || selector == "streamError") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setProperty:forKey:" || selector == "setDelegate:" ||
            selector == "scheduleInRunLoop:forMode:" ||
            selector == "removeFromRunLoop:forMode:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "delegate") {
            frame.generalPurpose[0] = object.associatedToken;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::XMLNode) {
        handled = true;
        auto updateText = [&](std::string text) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.text = std::move(text);
            }
        };
        auto extractElementName = [](const std::string& xml) {
            const size_t open = xml.find('<');
            if (open == std::string::npos) return std::string();
            size_t start = open + 1;
            if (start < xml.size() &&
                (xml[start] == '?' || xml[start] == '!')) {
                return std::string();
            }
            size_t end = start;
            while (end < xml.size() &&
                   !std::isspace(static_cast<unsigned char>(xml[end])) &&
                   xml[end] != '>' && xml[end] != '/') {
                ++end;
            }
            return xml.substr(start, end - start);
        };
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithXMLString:options:error:" ||
            selector == "initWithRootElement:") {
            std::string text;
            if (selector == "initWithXMLString:options:error:") {
                (void)win32FoundationStringValue(
                    frame, frame.generalPurpose[2], text);
                clearFoundationGuestErrorPointer(frame, frame.generalPurpose[4]);
            }
            updateText(std::move(text));
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithData:options:error:") {
            std::string text;
            bool foundText = false;
            {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(frame.generalPurpose[2]);
                    found != state().objects.end()) {
                    text = found->second.text;
                    foundText = true;
                }
            }
            if (foundText) updateText(std::move(text));
            clearFoundationGuestErrorPointer(frame, frame.generalPurpose[4]);
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "initWithContentsOfURL:options:error:") {
            const std::string path =
                foundationPathArgument(frame, frame.generalPurpose[2]);
            std::string bytes;
            if (readFoundationFileData(path, bytes) ==
                FoundationFileReadResult::Ok) {
                updateText(std::move(bytes));
                clearFoundationGuestErrorPointer(frame, frame.generalPurpose[4]);
                frame.generalPurpose[0] = receiver;
            } else {
                writeFoundationGuestErrorToken(frame, frame.generalPurpose[4], 260);
                frame.generalPurpose[0] = 0;
            }
            return core::Status::ok();
        }
        if (selector == "XMLString" || selector == "stringValue" ||
            selector == "description") {
            frame.generalPurpose[0] = createString(object.text);
            return core::Status::ok();
        }
        if (selector == "setStringValue:") {
            std::string value;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], value);
            updateText(std::move(value));
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "name" || selector == "localName") {
            frame.generalPurpose[0] =
                createString(extractElementName(object.text));
            return core::Status::ok();
        }
        if (selector == "rootElement") {
            if (object.text.empty()) {
                frame.generalPurpose[0] = 0;
            } else {
                frame.generalPurpose[0] =
                    createXMLNodeObject(state().nsXMLElementClass,
                                        object.text);
            }
            return core::Status::ok();
        }
        if (selector == "elementsForName:" ||
            selector == "elementsForLocalName:URI:") {
            frame.generalPurpose[0] = createArray({});
            return core::Status::ok();
        }
        if (selector == "nodesForXPath:error:") {
            clearFoundationGuestErrorPointer(frame, frame.generalPurpose[3]);
            frame.generalPurpose[0] = createArray({});
            return core::Status::ok();
        }
        if (selector == "attributeForName:" ||
            selector == "childAtIndex:" ||
            selector == "nextNode" || selector == "previousNode" ||
            selector == "parent" || selector == "URI" ||
            selector == "objectValue") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "childCount") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "children") {
            frame.generalPurpose[0] = createArray({});
            return core::Status::ok();
        }
        if (selector == "kind") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "addChild:" || selector == "removeChildAtIndex:" ||
            selector == "setChildren:" || selector == "setURI:" ||
            selector == "setName:" || selector == "detach" ||
            selector == "setAttributes:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "attributes") {
            frame.generalPurpose[0] = createArray({});
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::XMLParser) {
        handled = true;
        if (selector == "init" || selector == "initWithData:" ||
            selector == "initWithContentsOfURL:" ||
            selector == "initWithStream:") {
            if (selector == "initWithContentsOfURL:") {
                const std::string path =
                    foundationPathArgument(frame, frame.generalPurpose[2]);
                std::string bytes;
                if (readFoundationFileData(path, bytes) ==
                    FoundationFileReadResult::Ok) {
                    std::lock_guard lock(state().mutex);
                    if (const auto found = state().objects.find(receiver);
                        found != state().objects.end()) {
                        found->second.text = std::move(bytes);
                    }
                }
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "setDelegate:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.associatedToken = frame.generalPurpose[2];
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "delegate") {
            frame.generalPurpose[0] = object.associatedToken;
            return core::Status::ok();
        }
        if (selector == "parse" || selector == "parseWithOptions:" ||
            selector == "parseFromStream") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "parserError" || selector == "abortParsing" ||
            selector == "setShouldProcessNamespaces:" ||
            selector == "setShouldReportNamespacePrefixes:" ||
            selector == "setShouldResolveExternalEntities:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "shouldProcessNamespaces" ||
            selector == "shouldReportNamespacePrefixes" ||
            selector == "shouldResolveExternalEntities") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::URLRequest) {
        handled = true;
        auto update = [&](auto&& mutator) {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                mutator(found->second);
            }
        };
        if (selector == "init" || selector == "initWithURL:" ||
            selector == "initWithURL:cachePolicy:timeoutInterval:") {
            if (selector != "init") {
                update([&](ObjectPayload& payload) {
                    payload.targetToken = frame.generalPurpose[2];
                });
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "URL") {
            frame.generalPurpose[0] = object.targetToken;
            return core::Status::ok();
        }
        if (selector == "setURL:") {
            update([&](ObjectPayload& payload) {
                payload.targetToken = frame.generalPurpose[2];
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "HTTPMethod") {
            frame.generalPurpose[0] =
                createString(object.text.empty() ? "GET" : object.text);
            return core::Status::ok();
        }
        if (selector == "setHTTPMethod:") {
            std::string method;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], method);
            update([&](ObjectPayload& payload) {
                payload.text = std::move(method);
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "HTTPBody") {
            frame.generalPurpose[0] = object.userInfoToken;
            return core::Status::ok();
        }
        if (selector == "setHTTPBody:") {
            update([&](ObjectPayload& payload) {
                payload.userInfoToken = frame.generalPurpose[2];
            });
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "HTTPBodyStream") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setHTTPBodyStream:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "timeoutInterval") {
            setLaneDouble(frame, 0, 60.0);
            return core::Status::ok();
        }
        if (selector == "setTimeoutInterval:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "cachePolicy") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setCachePolicy:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "allHTTPHeaderFields") {
            frame.generalPurpose[0] = createDictionary({});
            return core::Status::ok();
        }
        if (selector == "setAllHTTPHeaderFields:" ||
            selector == "setValue:forHTTPHeaderField:" ||
            selector == "addValue:forHTTPHeaderField:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "valueForHTTPHeaderField:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "HTTPShouldHandleCookies" ||
            selector == "HTTPShouldUsePipelining" ||
            selector == "allowsCellularAccess") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setHTTPShouldHandleCookies:" ||
            selector == "setHTTPShouldUsePipelining:" ||
            selector == "setAllowsCellularAccess:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "copy" || selector == "copyWithZone:" ||
            selector == "mutableCopy" ||
            selector == "mutableCopyWithZone:") {
            const bool mutableCopy = selector.starts_with("mutableCopy");
            const uint64_t copy = createURLRequestObject(
                mutableCopy ? state().nsMutableURLRequestClass
                            : state().nsURLRequestClass,
                object.targetToken);
            if (copy != 0) {
                std::lock_guard lock(state().mutex);
                if (const auto found = state().objects.find(copy);
                    found != state().objects.end()) {
                    found->second.text = object.text;
                    found->second.userInfoToken = object.userInfoToken;
                }
            }
            frame.generalPurpose[0] = copy;
            return core::Status::ok();
        }
        if (selector == "description") {
            frame.generalPurpose[0] = createString(
                "<NSURLRequest " + object.text + ">");
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::URLSession) {
        handled = true;
        if (selector == "init") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector.starts_with("dataTaskWith") ||
            selector.starts_with("downloadTaskWith") ||
            selector.starts_with("uploadTaskWith") ||
            selector.starts_with("streamTaskWith")) {
            const uint64_t task = createKindTokenObject(
                state().nsURLSessionTaskClass, ObjectKind::URLSessionTask);
            frame.generalPurpose[0] = task;
            return core::Status::ok();
        }
        if (selector == "invalidateAndCancel" ||
            selector == "finishTasksAndInvalidate" ||
            selector == "resetWithCompletionHandler:" ||
            selector == "flushWithCompletionHandler:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "getAllTasksWithCompletionHandler:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "configuration" ||
            selector == "delegateQueue") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "delegate" || selector == "sessionDescription") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setSessionDescription:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::URLSessionConfiguration) {
        handled = true;
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:") {
            frame.generalPurpose[0] = selector == "init"
                ? receiver : createKindTokenObject(
                      state().nsURLSessionConfigurationClass,
                      ObjectKind::URLSessionConfiguration);
            return core::Status::ok();
        }
        if (selector == "HTTPAdditionalHeaders" ||
            selector == "HTTPCookieStorage" ||
            selector == "URLCache" ||
            selector == "protocolClasses" ||
            selector == "connectionProxyDictionary") {
            frame.generalPurpose[0] = selector == "HTTPAdditionalHeaders"
                ? createDictionary({}) : selector == "protocolClasses"
                ? createArray({}) : 0;
            return core::Status::ok();
        }
        if (selector == "timeoutIntervalForRequest") {
            setLaneDouble(frame, 0, 60.0);
            return core::Status::ok();
        }
        if (selector == "timeoutIntervalForResource") {
            setLaneDouble(frame, 0, 604800.0);
            return core::Status::ok();
        }
        if (selector == "allowsCellularAccess" ||
            selector == "waitsForConnectivity" ||
            selector == "discretionary" ||
            selector == "HTTPShouldUsePipelining") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "requestCachePolicy" ||
            selector == "networkServiceType" ||
            selector == "HTTPMaximumConnectionsPerHost") {
            frame.generalPurpose[0] =
                selector == "HTTPMaximumConnectionsPerHost" ? 6U : 0U;
            return core::Status::ok();
        }
        if (selector.starts_with("set") || selector == "setRequestCachePolicy:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::URLSessionTask) {
        handled = true;
        if (selector == "resume" || selector == "cancel" ||
            selector == "suspend") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "state") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "taskIdentifier" ||
            selector == "countOfBytesReceived" ||
            selector == "countOfBytesSent" ||
            selector == "countOfBytesExpectedToReceive" ||
            selector == "countOfBytesExpectedToSend") {
            frame.generalPurpose[0] = selector == "taskIdentifier" ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "originalRequest" ||
            selector == "currentRequest" ||
            selector == "response" || selector == "error") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "taskDescription" ||
            selector == "setTaskDescription:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::HTTPCookie) {
        handled = true;
        auto propertyValue = [&](std::string_view key) -> uint64_t {
            if (object.pointerValue == 0) return 0;
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(object.pointerValue);
            if (found == state().objects.end() ||
                found->second.kind != ObjectKind::Dictionary) {
                return 0;
            }
            const auto value = found->second.keyedValues.find(std::string(key));
            return value == found->second.keyedValues.end() ? 0 : value->second;
        };
        if (selector == "init") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "properties") {
            frame.generalPurpose[0] = object.pointerValue;
            return core::Status::ok();
        }
        if (selector == "name") {
            frame.generalPurpose[0] = propertyValue("Name");
            return core::Status::ok();
        }
        if (selector == "value") {
            frame.generalPurpose[0] = propertyValue("Value");
            return core::Status::ok();
        }
        if (selector == "path") {
            frame.generalPurpose[0] = propertyValue("Path");
            return core::Status::ok();
        }
        if (selector == "domain") {
            frame.generalPurpose[0] = propertyValue("Domain");
            return core::Status::ok();
        }
        if (selector == "expiresDate" || selector == "portList" ||
            selector == "comment" || selector == "commentURL") {
            frame.generalPurpose[0] = propertyValue("Expires");
            return core::Status::ok();
        }
        if (selector == "isSecure" || selector == "isHTTPOnly" ||
            selector == "sessionOnly") {
            frame.generalPurpose[0] = propertyValue("Secure") != 0 ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "version") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "description" || selector == "copy" ||
            selector == "copyWithZone:") {
            if (selector == "description") {
                frame.generalPurpose[0] = createString("<NSHTTPCookie>");
            } else {
                const uint64_t copy = createKindTokenObject(
                    state().nsHTTPCookieClass, ObjectKind::HTTPCookie);
                if (copy != 0) {
                    std::lock_guard lock(state().mutex);
                    if (const auto found = state().objects.find(copy);
                        found != state().objects.end()) {
                        found->second.pointerValue = object.pointerValue;
                    }
                }
                frame.generalPurpose[0] = copy;
            }
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    if (object.kind == ObjectKind::UndoManager) {
        handled = true;
        if (selector == "init") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "prepareWithInvocationTarget:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "delegate") {
            frame.generalPurpose[0] = object.associatedToken;
            return core::Status::ok();
        }
        if (selector == "setDelegate:") {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                found->second.associatedToken = frame.generalPurpose[2];
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "canUndo" || selector == "canRedo" ||
            selector == "groupingLevel" || selector == "levelsOfUndo") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "undoActionName" || selector == "redoActionName") {
            frame.generalPurpose[0] = createString("");
            return core::Status::ok();
        }
        if (selector == "undoMenuTitleForUndoActionName:" ||
            selector == "redoMenuTitleForUndoActionName:") {
            std::string name;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[2], name);
            frame.generalPurpose[0] = createString(std::move(name));
            return core::Status::ok();
        }
        if (selector == "groupsByEvent") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "runLoopModes") {
            frame.generalPurpose[0] = createArray({});
            return core::Status::ok();
        }
        if (selector == "beginUndoGrouping" ||
            selector == "endUndoGrouping" || selector == "undo" ||
            selector == "redo" || selector == "undoNestedGroup" ||
            selector == "removeAllActions" ||
            selector == "removeAllActionsWithTarget:" ||
            selector == "registerUndoWithTarget:selector:object:" ||
            selector == "enableUndoRegistration" ||
            selector == "disableUndoRegistration" ||
            selector == "setActionName:" ||
            selector == "setGroupsByEvent:" ||
            selector == "setLevelsOfUndo:" ||
            selector == "setActionIsDiscardable:" ||
            selector == "setRunLoopModes:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "description") {
            frame.generalPurpose[0] = createString("<NSUndoManager>");
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }

    return core::Status::ok();
}

core::Status dispatchWin32FoundationSuperMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    uint64_t superClassToken, bool& handled) {
    handled = false;
    auto kind = classKind(superClassToken);
    // A guest shadow class may directly inherit from a host Foundation
    // compatibility class whose methods are serviced by this runtime instead
    // of libobjc2. Walk to the host ancestor so super sends such as
    // [super init] resolve to the Foundation compatibility behaviour.
    for (unsigned depth = 0; !kind.has_value() && superClassToken != 0 && depth < 64;
         ++depth) {
        const auto parent = objc::superclassAddress(superClassToken);
        if (!parent.has_value() || *parent == 0 ||
            *parent == superClassToken) {
            break;
        }
        superClassToken = *parent;
        kind = classKind(superClassToken);
    }
    if (!kind.has_value()) return core::Status::ok();
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector = objc::selectorName(frame.generalPurpose[1]);
    if (selector == "init" || selector.starts_with("initWith") ||
        selector.starts_with("initFileURL") ||
        selector.starts_with("initAbsoluteURL")) {
        frame.generalPurpose[0] = receiver;
        handled = true;
        return core::Status::ok();
    }
    if (selector == "dealloc" || selector == "release" ||
        selector == "autorelease" || selector == "retain") {
        frame.generalPurpose[0] = receiver;
        handled = true;
        return core::Status::ok();
    }
    if (*kind == ObjectKind::String) {
        std::string text;
        if (foundationTextForGuestStringObject(frame, receiver, text)) {
            ObjectPayload payload;
            payload.kind = ObjectKind::String;
            payload.text = std::move(text);
            handled = true;
            return dispatchStringMessage(frame, payload, selector, handled);
        }
    }
    return core::Status::ok();
}

core::Status dispatchWin32FoundationMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    bool& handled) {
    handled = false;
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector = objc::selectorName(frame.generalPurpose[1]);
    if (std::getenv("MOSAIC_TRACE_FOUNDATION") != nullptr) {
        std::fprintf(stderr, "[MosaicFM] recv=0x%llx sel=%.*s\n",
                     static_cast<unsigned long long>(receiver),
                     static_cast<int>(selector.size()), selector.data());
        std::fflush(stderr);
    }

    const auto guestImplements = [&](uint64_t selectorToken) {
        uint64_t hostClass = 0;
        if (objc::windowsHostObjectClass(receiver, hostClass)) return false;
        uint64_t isa = 0;
        if (!readGuestScalar(frame, receiver, isa) || isa == 0) return false;
        const auto method = objc::resolveMethod(isa, selectorToken, false);
        return method.has_value() && method->implementation != 0;
    };
    if (selector == "valueForKey:" || selector == "valueForKeyPath:") {
        bool deferToKindDispatch = false;
        if (selector == "valueForKey:") {
            {
                std::lock_guard lock(state().mutex);
                deferToKindDispatch =
                    state().objects.find(receiver) != state().objects.end();
            }
            if (!deferToKindDispatch) {
                uint64_t isa = 0;
                if (readGuestScalar(frame, receiver, isa) &&
                    ((state().nsConstantArrayClass != nullptr &&
                      isa == reinterpret_cast<uint64_t>(
                                 state().nsConstantArrayClass)) ||
                     (state().nsConstantDictionaryClass != nullptr &&
                      isa == reinterpret_cast<uint64_t>(
                                 state().nsConstantDictionaryClass)))) {
                    deferToKindDispatch = true;
                }
            }
        }
        if (!deferToKindDispatch &&
            guestImplements(frame.generalPurpose[1])) {
            deferToKindDispatch = true;
        }
        if (!deferToKindDispatch) {
            std::string keyPath;
            uint64_t result = 0;
            if (win32FoundationStringValue(frame, frame.generalPurpose[2],
                                           keyPath) &&
                !keyPath.empty()) {
                if (selector == "valueForKey:") {
                    (void)foundationGetField(frame, receiver, keyPath, result);
                } else {
                    (void)foundationResolveKeyPath(
                        frame, receiver, keyPath, result);
                }
            }
            frame.generalPurpose[0] = result;
            handled = true;
            return core::Status::ok();
        }
    }
    if ((selector == "setValue:forKey:" || selector == "setValue:forKeyPath:") &&
        !guestImplements(frame.generalPurpose[1]) &&
        !([&]() {
            if (selector != "setValue:forKey:") return false;
            std::lock_guard lock(state().mutex);
            const auto found = state().objects.find(receiver);
            return found != state().objects.end() &&
                   (found->second.kind == ObjectKind::Dictionary ||
                    found->second.kind == ObjectKind::UserDefaults);
        })()) {
        std::string keyPath;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[3],
                                        keyPath) ||
            keyPath.empty()) {
            frame.generalPurpose[0] = 0;
            handled = true;
            return core::Status::ok();
        }
        const uint64_t value = frame.generalPurpose[2];
        const size_t separator = keyPath.find('.');
        if (selector == "setValue:forKeyPath:" &&
            separator != std::string::npos) {
            uint64_t container = 0;
            if (!foundationResolveKeyPath(frame, receiver,
                                          keyPath.substr(0, separator),
                                          container) ||
                container == 0) {
                frame.generalPurpose[0] = 0;
                handled = true;
                return core::Status::ok();
            }
            auto nestedFrame = frame;
            nestedFrame.generalPurpose = {};
            nestedFrame.vectors = {};
            nestedFrame.generalPurpose[0] = container;
            nestedFrame.generalPurpose[1] =
                objc::internSelector("setValue:forKey:");
            nestedFrame.generalPurpose[2] = value;
            const std::string leaf = keyPath.substr(separator + 1);
            const uint64_t leafToken = createString(leaf);
            nestedFrame.generalPurpose[3] = leafToken;
            bool nestedHandled = false;
            const auto status =
                dispatchWin32FoundationMessage(nestedFrame, nestedHandled);
            frame.generalPurpose[0] = nestedFrame.generalPurpose[0];
            handled = true;
            return status;
        }
        bool stored = false;
        {
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end()) {
                if (found->second.kind == ObjectKind::Dictionary) {
                    if (value == 0) {
                        found->second.keyedValues.erase(keyPath);
                    } else {
                        found->second.keyedValues.insert_or_assign(keyPath,
                                                                   value);
                    }
                    stored = true;
                }
            }
        }
        if (!stored) {
            std::string capitalized = keyPath;
            capitalized[0] = static_cast<char>(std::toupper(
                static_cast<unsigned char>(capitalized[0])));
            const uint64_t setter =
                objc::internSelector("set" + capitalized + ":");
            if (const auto method =
                    objc::resolveWindowsHostMethod(receiver, setter);
                method.has_value() && !method->hostStub &&
                !method->hostDispatch && method->implementation != 0) {
                std::array<uint64_t, 8> arguments{};
                arguments[0] = receiver;
                arguments[1] = setter;
                arguments[2] = value;
                uint64_t ignored = 0;
                if (invokeFoundationGuestFunction(
                        method->implementation, arguments, 3, ignored)) {
                    stored = true;
                }
            }
            if (!stored) {
                uint64_t classToken = 0;
                if (!objc::windowsHostObjectClass(receiver, classToken)) {
                    if (const auto* bytes = readableGuestBytes(
                            frame, receiver, sizeof(classToken));
                        bytes != nullptr) {
                        std::memcpy(&classToken, bytes, sizeof(classToken));
                    }
                }
                if (classToken != 0) {
                    if (const auto method = objc::resolveMethod(
                            classToken, setter, false);
                        method.has_value() &&
                        method->implementation != 0) {
                        std::array<uint64_t, 8> arguments{};
                        arguments[0] = receiver;
                        arguments[1] = setter;
                        arguments[2] = value;
                        uint64_t ignored = 0;
                        if (invokeFoundationGuestFunction(
                                method->implementation, arguments, 3,
                                ignored)) {
                            stored = true;
                        }
                    }
                    if (!stored) {
                        uint64_t ivar = objc::windowsClassGetInstanceVariable(
                            classToken, "_" + keyPath);
                        if (ivar == 0) {
                            ivar = objc::windowsClassGetInstanceVariable(
                                classToken, keyPath);
                        }
                        uint64_t offset = 0;
                        if (ivar != 0 &&
                            objc::windowsGuestIvarOffset(ivar, offset)) {
                            if (auto* bytes = writableGuestBytes(
                                    frame, receiver + offset, sizeof(value));
                                bytes != nullptr) {
                                std::memcpy(bytes, &value, sizeof(value));
                                stored = true;
                            }
                        }
                    }
                }
            }
        }
        frame.generalPurpose[0] = stored ? 1U : 0U;
        handled = true;
        return core::Status::ok();
    }

    if (selector == "newTaggedNSStringWithASCIIBytes_:length_:") {
        const uint64_t bytesAddress = frame.generalPurpose[2];
        const uint64_t count = frame.generalPurpose[3];
        std::string text;
        if (count > (1ULL << 24)) {
            frame.generalPurpose[0] = 0;
            handled = true;
            return core::Status::ok();
        }
        if (count != 0) {
            const auto* bytes = readableGuestBytes(
                frame, bytesAddress, static_cast<size_t>(count));
            if (bytes == nullptr) {
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "newTaggedNSStringWithASCIIBytes:length: bytes are unmapped");
            }
            text.assign(reinterpret_cast<const char*>(bytes),
                        static_cast<size_t>(count));
        }
        frame.generalPurpose[0] = createString(std::move(text));
        handled = true;
        return core::Status::ok();
    }

    if (selector == "willChangeValueForKey:" ||
        selector == "didChangeValueForKey:" ||
        selector == "willChangeValueForKey:withSetMutation:usingObjects:" ||
        selector == "didChangeValueForKey:withSetMutation:usingObjects:") {
        bool hasOverride = false;
        uint64_t receiverClass = 0;
        if (objc::windowsHostObjectClass(receiver, receiverClass)) {
            hasOverride =
                objc::resolveWindowsHostMethod(receiver, frame.generalPurpose[1])
                    .has_value() ||
                objc::resolveMethod(receiverClass, frame.generalPurpose[1],
                                    false)
                    .has_value();
        } else if (const auto* bytes =
                       readableGuestBytes(frame, receiver, sizeof(uint64_t));
                   bytes != nullptr) {
            uint64_t isa = 0;
            std::memcpy(&isa, bytes, sizeof(isa));
            hasOverride =
                isa != 0 &&
                objc::resolveMethod(isa, frame.generalPurpose[1], false)
                    .has_value();
        } else if (objc::isWindowsHostClass(reinterpret_cast<void*>(receiver))) {
            hasOverride =
                objc::resolveMethod(receiver, frame.generalPurpose[1], true)
                    .has_value();
        }
        if (!hasOverride) {
            frame.generalPurpose[0] = receiver;
            handled = true;
            return core::Status::ok();
        }
    }
    if (selector == "mutableSetValueForKey:" ||
        selector == "mutableArrayValueForKey:") {
        std::string key;
        if (!win32FoundationStringValue(frame, frame.generalPurpose[2], key)) {
            frame.generalPurpose[0] = 0;
            handled = true;
            return core::Status::ok();
        }

        uint64_t classToken = 0;
        std::string ignoredName;
        if (!objc::windowsHostObjectClass(receiver, classToken)) {
            if (objc::windowsRuntimeClassName(receiver, ignoredName)) {
                classToken = receiver;
            } else if (const auto* bytes = readableGuestBytes(
                           frame, receiver, sizeof(uint64_t));
                       bytes != nullptr) {
                std::memcpy(&classToken, bytes, sizeof(classToken));
            }
        }
        uint64_t ivar = 0;
        if (classToken != 0) {
            ivar = objc::windowsClassGetInstanceVariable(
                classToken, "_" + key);
            if (ivar == 0) {
                ivar = objc::windowsClassGetInstanceVariable(classToken, key);
            }
        }
        uint64_t offset = 0;
        const bool hasOffset =
            ivar != 0 && objc::windowsGuestIvarOffset(ivar, offset);
        uint64_t value = 0;
        if (hasOffset) {
            if (const auto* bytes = readableGuestBytes(
                    frame, receiver + offset, sizeof(value));
                bytes != nullptr) {
                std::memcpy(&value, bytes, sizeof(value));
            }
        }
        if (value == 0) {
            value = selector == "mutableSetValueForKey:"
                ? createSet({}, true)
                : createArray({}, true);
            if (hasOffset && value != 0) {
                if (auto* bytes = writableGuestBytes(
                        frame, receiver + offset, sizeof(value));
                    bytes != nullptr) {
                    std::memcpy(bytes, &value, sizeof(value));
                }
            }
        }
        frame.generalPurpose[0] = value;
        handled = true;
        return core::Status::ok();
    }

    if (const auto kind = classKind(receiver); kind.has_value()) {
        return dispatchClassMessage(frame, *kind, receiver, selector, handled);
    }

    ObjectPayload payload;
    bool tracked = false;
    {
        uint64_t isa = 0;
        if (readGuestScalar(frame, receiver, isa) && isa != 0) {
            if (isa == reinterpret_cast<uint64_t>(state().nsConstantArrayClass)) {
                uint64_t count = 0;
                uint64_t elements = 0;
                if (readGuestScalar(frame, receiver + 8, count) &&
                    readGuestScalar(frame, receiver + 16, elements)) {
                    payload.kind = ObjectKind::Array;
                    if (count <= (1ULL << 20) && count != 0 && elements != 0) {
                        const auto* bytes = readableGuestBytes(
                            frame, elements,
                            static_cast<size_t>(count) * sizeof(uint64_t));
                        if (bytes != nullptr) {
                            payload.values.resize(static_cast<size_t>(count));
                            std::memcpy(payload.values.data(), bytes,
                                        static_cast<size_t>(count) *
                                            sizeof(uint64_t));
                        }
                    }
                    tracked = true;
                }
            } else if (isa == reinterpret_cast<uint64_t>(
                                  state().nsConstantDictionaryClass)) {
                uint64_t count = 0;
                uint64_t keysPointer = 0;
                uint64_t valuesPointer = 0;
                if (readGuestScalar(frame, receiver + 16, count) &&
                    readGuestScalar(frame, receiver + 24, keysPointer) &&
                    readGuestScalar(frame, receiver + 32, valuesPointer)) {
                    payload.kind = ObjectKind::Dictionary;
                    if (count <= (1ULL << 20) && count != 0 &&
                        keysPointer != 0 && valuesPointer != 0) {
                        const auto* keyBytes = readableGuestBytes(
                            frame, keysPointer,
                            static_cast<size_t>(count) * sizeof(uint64_t));
                        const auto* valueBytes = readableGuestBytes(
                            frame, valuesPointer,
                            static_cast<size_t>(count) * sizeof(uint64_t));
                        if (keyBytes != nullptr && valueBytes != nullptr) {
                            for (uint64_t index = 0; index < count; ++index) {
                                uint64_t keyToken = 0;
                                uint64_t valueToken = 0;
                                std::memcpy(&keyToken,
                                            keyBytes + index * sizeof(uint64_t),
                                            sizeof(keyToken));
                                std::memcpy(&valueToken,
                                            valueBytes + index * sizeof(uint64_t),
                                            sizeof(valueToken));
                                std::string key;
                                if (win32FoundationStringValue(frame, keyToken,
                                                               key)) {
                                    payload.keyedValues.insert_or_assign(
                                        std::move(key), valueToken);
                                }
                            }
                        }
                    }
                    tracked = true;
                }
            } else if (isa == reinterpret_cast<uint64_t>(
                                  state().nsConstantIntegerNumberClass)) {
                int64_t value = 0;
                if (readGuestScalar(frame, receiver + 16, value)) {
                    payload.kind = ObjectKind::Number;
                    payload.integerValue = value;
                    payload.text = std::to_string(value);
                    tracked = true;
                }
            } else if (isa == reinterpret_cast<uint64_t>(
                                  state().nsConstantDoubleNumberClass)) {
                uint64_t bits = 0;
                if (readGuestScalar(frame, receiver + 8, bits)) {
                    double value = 0.0;
                    const uint32_t low = static_cast<uint32_t>(bits);
                    if ((bits & 0xffffffff00000000ULL) == 0 && low != 0) {
                        float narrowed = 0.0f;
                        std::memcpy(&narrowed, &low, sizeof(narrowed));
                        value = static_cast<double>(narrowed);
                    } else {
                        std::memcpy(&value, &bits, sizeof(value));
                    }
                    char text[64]{};
                    std::snprintf(text, sizeof(text), "%.17g", value);
                    payload.kind = ObjectKind::Number;
                    payload.text = text;
                    tracked = true;
                }
            }
        }
    }
    if (!tracked) {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(receiver);
        if (found != state().objects.end()) {
            payload = found->second;
            tracked = true;
        }
    }
    if (!tracked) {
        uint64_t hostClass = 0;
        std::string receiverClassName;
        if (objc::windowsHostObjectClass(receiver, hostClass) &&
            objc::isWindowsHostClass(reinterpret_cast<void*>(hostClass)) &&
            objc::windowsRuntimeClassName(hostClass, receiverClassName) &&
            (receiverClassName == "NSRecursiveLock" ||
             receiverClassName == "NSLock")) {
            if (selector == "init" || selector == "lock" ||
                selector == "unlock" || selector == "setName:") {
                frame.generalPurpose[0] = receiver;
                handled = true;
                return core::Status::ok();
            }
            if (selector == "tryLock" || selector == "lockBeforeDate:") {
                frame.generalPurpose[0] = 1;
                handled = true;
                return core::Status::ok();
            }
        }
        std::string swiftText;
        uint64_t swiftUtf8Address = 0;
        if (readSwiftNativeStringView(frame, receiver, swiftText,
                                      swiftUtf8Address)) {
            payload.kind = ObjectKind::String;
            payload.text = std::move(swiftText);
            payload.utf8Address = swiftUtf8Address;
        } else {
            // NSString constants live in the guest's __cfstring section as
            // {isa, flags, cString, length}. The isa slot is a relocated
            // CFConstantStringClassReference data import, so compare it against
            // the host class instead of expecting an object-map entry.
            uint64_t isa = 0;
            auto& value = state();
            const bool isConstantString =
                readGuestScalar(frame, receiver, isa) &&
                value.nsConstantStringClass != nullptr &&
                isa == reinterpret_cast<uint64_t>(value.nsConstantStringClass);
            if (!isConstantString) {
                bool guestSubclassHandled = false;
                uint64_t hostClass = 0;
                uint64_t receiverClass = 0;
                const bool hostReceiver =
                    objc::windowsHostObjectClass(receiver, hostClass);
                if (hostReceiver) {
                    receiverClass = hostClass;
                } else if (readGuestScalar(frame, receiver, receiverClass)) {
                    // Guest-backed subclass instances carry the guest class
                    // metadata token in their first word.
                }
                const auto hasGuestOverride = [&](uint64_t selector) {
                    if (hostReceiver &&
                        objc::resolveWindowsHostMethod(receiver, selector)
                            .has_value()) {
                        return true;
                    }
                    if (receiverClass == 0) return false;
                    const auto method = objc::resolveMethod(
                        receiverClass, selector, false);
                    return method.has_value() &&
                           method->implementation != 0;
                };
                if (receiverClass != 0 && value.nsStringClass != nullptr &&
                    isFoundationClassOrSubclass(
                        receiverClass,
                        reinterpret_cast<uint64_t>(value.nsStringClass))) {
                    // Let methods implemented by the guest NSString subclass
                    // (PackedPaths' PathEntryBackedString, for example) run
                    // before falling back to the host string implementation.
                    if (!hasGuestOverride(frame.generalPurpose[1])) {
                        std::string guestText;
                        uint64_t utf8Address = 0;
                        if (foundationTextForGuestStringObject(
                                frame, receiver, guestText, &utf8Address)) {
                            payload.kind = ObjectKind::String;
                            payload.text = std::move(guestText);
                            payload.utf8Address = utf8Address;
                            tracked = true;
                            guestSubclassHandled = true;
                        }
                    }
                }
                if (!guestSubclassHandled && value.nsURLClass != nullptr &&
                    receiverClass != 0 &&
                    isFoundationClassOrSubclass(
                        receiverClass,
                        reinterpret_cast<uint64_t>(value.nsURLClass))) {
                    // Guest NSURL subclasses such as PackedPaths'
                    // PathEntryBackedURL override path/fileSystemRepresentation
                    // but inherit the rest of NSURL (fileReferenceURL, ...).
                    if (!hasGuestOverride(frame.generalPurpose[1])) {
                        std::string guestPath;
                        if (foundationTextForGuestStringObject(
                                frame, receiver, guestPath)) {
                            payload.kind = ObjectKind::URL;
                            payload.text =
                                normalizeFoundationPath(std::move(guestPath));
                            tracked = true;
                            guestSubclassHandled = true;
                        }
                    }
                }
                if (!guestSubclassHandled) {
                    // Toll-free bridged CoreFoundation containers/strings
                    // live in the CoreFoundation runtime table rather than
                    // the Foundation object table.
                    std::vector<uint64_t> cfValues;
                    std::vector<std::pair<uint64_t, uint64_t>> cfEntries;
                    if (win32CoreFoundationCFStringValue(receiver,
                                                          swiftText)) {
                        payload.kind = ObjectKind::String;
                        payload.text = swiftText;
                        payload.utf8Address = allocateFoundationCString(
                            payload.text);
                        tracked = true;
                        guestSubclassHandled = true;
                    } else if (win32CoreFoundationURLValue(
                                   frame, receiver, swiftText)) {
                        payload.kind = ObjectKind::URL;
                        payload.text = normalizeFoundationPath(
                            std::move(swiftText));
                        tracked = true;
                        guestSubclassHandled = true;
                    } else if (win32CoreFoundationArrayValues(
                                   receiver, cfValues)) {
                        payload.kind = ObjectKind::Array;
                        payload.values = std::move(cfValues);
                        tracked = true;
                        guestSubclassHandled = true;
                    } else if (win32CoreFoundationSetValues(receiver,
                                                            cfValues)) {
                        payload.kind = ObjectKind::Set;
                        payload.values = std::move(cfValues);
                        tracked = true;
                        guestSubclassHandled = true;
                    } else if (win32CoreFoundationDictionaryEntries(
                                   receiver, cfEntries)) {
                        payload.kind = ObjectKind::Dictionary;
                        for (const auto& [keyToken, valueToken] : cfEntries) {
                            std::string key;
                            if (win32FoundationStringValue(
                                    frame, keyToken, key)) {
                                payload.keyedValues.insert_or_assign(
                                    std::move(key), valueToken);
                            }
                        }
                        tracked = true;
                        guestSubclassHandled = true;
                    } else if (win32CoreFoundationDataValue(
                                   receiver, swiftText)) {
                        payload.kind = ObjectKind::Data;
                        payload.text = std::move(swiftText);
                        payload.utf8Address =
                            allocateFoundationCString(payload.text);
                        tracked = true;
                        guestSubclassHandled = true;
                    }
                }
                if (!guestSubclassHandled) {
                    return core::Status::ok();
                }
            } else {
                uint64_t bytes = 0;
                int64_t length = 0;
                if (!readGuestScalar(frame, receiver + 2U * sizeof(uint64_t), bytes) ||
                    !readGuestScalar(frame, receiver + 3U * sizeof(uint64_t), length) ||
                    length < 0 || length > (1 << 20)) {
                    return core::Status::ok();
                }
                payload.kind = ObjectKind::String;
                payload.utf8Address = bytes;
                if (bytes != 0) {
                    if (const auto* text = readableGuestBytes(
                            frame, bytes, static_cast<size_t>(length));
                        text != nullptr) {
                        payload.text.assign(reinterpret_cast<const char*>(text),
                                            static_cast<size_t>(length));
                    }
                }
            }
        }
    }

    if (payload.kind == ObjectKind::String)
        return dispatchStringMessage(frame, payload, selector, handled);
    if (payload.kind == ObjectKind::Notification)
        return dispatchNotificationMessage(frame, receiver, payload, selector,
                                           handled);
    if (payload.kind == ObjectKind::Timer)
        return dispatchTimerMessage(frame, receiver, payload, selector,
                                    handled);
    if (payload.kind == ObjectKind::RunLoop)
        return dispatchRunLoopMessage(frame, receiver, payload, selector,
                                      handled);
    if (payload.kind == ObjectKind::Locale)
        return dispatchLocaleMessage(frame, receiver, payload, selector,
                                     handled);
    if (payload.kind == ObjectKind::DateFormatter ||
        payload.kind == ObjectKind::ISO8601DateFormatter)
        return dispatchDateFormatterMessage(frame, receiver, payload, selector,
                                            handled);
    if (payload.kind == ObjectKind::FileHandle)
        return dispatchFileHandleMessage(frame, receiver, payload, selector,
                                         handled);
    if (payload.kind == ObjectKind::DirectoryEnumerator)
        return dispatchDirectoryEnumeratorMessage(
            frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Null)
        return dispatchNullMessage(frame, receiver, payload, selector,
                                   handled);
    if (payload.kind == ObjectKind::ValueTransformer)
        return dispatchValueTransformerMessage(frame, receiver, payload,
                                               selector, handled);
    if (payload.kind == ObjectKind::PointerArray ||
        payload.kind == ObjectKind::UUID ||
        payload.kind == ObjectKind::SortDescriptor ||
        payload.kind == ObjectKind::Predicate ||
        payload.kind == ObjectKind::MethodSignature ||
        payload.kind == ObjectKind::Invocation ||
        payload.kind == ObjectKind::HashTable ||
        payload.kind == ObjectKind::Operation ||
        payload.kind == ObjectKind::Lock ||
        payload.kind == ObjectKind::Condition ||
        payload.kind == ObjectKind::FileCoordinator ||
        payload.kind == ObjectKind::FileWrapper ||
        payload.kind == ObjectKind::Coder ||
        payload.kind == ObjectKind::DateComponents ||
        payload.kind == ObjectKind::Calendar ||
        payload.kind == ObjectKind::TimeZone ||
        payload.kind == ObjectKind::URLComponents ||
        payload.kind == ObjectKind::QueryItem ||
        payload.kind == ObjectKind::Formatter ||
        payload.kind == ObjectKind::Progress ||
        payload.kind == ObjectKind::Task ||
        payload.kind == ObjectKind::Pipe ||
        payload.kind == ObjectKind::Stream ||
        payload.kind == ObjectKind::XMLNode ||
        payload.kind == ObjectKind::XMLParser ||
        payload.kind == ObjectKind::URLRequest ||
        payload.kind == ObjectKind::URLSession ||
        payload.kind == ObjectKind::URLSessionConfiguration ||
        payload.kind == ObjectKind::URLSessionTask ||
        payload.kind == ObjectKind::HTTPCookie ||
        payload.kind == ObjectKind::UndoManager) {
        auto status = dispatchExtendedFoundationMessage(
            frame, receiver, payload, selector, handled);
        if (!status || handled) return status;
    }
    if (payload.kind == ObjectKind::Array)
        return dispatchArrayMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Set)
        return dispatchSetMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Dictionary)
        return dispatchDictionaryMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::MapTable)
        return dispatchMapTableMessage(frame, receiver, selector, handled);
    if (payload.kind == ObjectKind::Bundle)
        return dispatchBundleMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::URL)
        return dispatchURLMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Value)
        return dispatchValueMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::RegularExpression)
        return dispatchRegularExpressionMessage(
            frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::TextCheckingResult)
        return dispatchTextCheckingResultMessage(
            frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Enumerator)
        return dispatchEnumeratorMessage(
            frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Number)
        return dispatchNumberMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Date)
        return dispatchDateMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::UserDefaults)
        return dispatchUserDefaultsMessage(frame, selector, handled);
    if (payload.kind == ObjectKind::ProcessInfo)
        return dispatchProcessInfoMessage(frame, selector, handled);
    if (payload.kind == ObjectKind::Thread)
        return dispatchThreadMessage(frame, selector, handled);
    if (payload.kind == ObjectKind::FileManager)
        return dispatchFileManagerMessage(frame, receiver, selector, handled);
    if (payload.kind == ObjectKind::CharacterSet)
        return dispatchCharacterSetMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Data)
        return dispatchDataMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::OperationQueue)
        return dispatchOperationQueueMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::NotificationCenter)
        return dispatchNotificationCenterMessage(frame, receiver, selector, handled);
    if (payload.kind == ObjectKind::Error)
        return dispatchErrorMessage(frame, receiver, payload, selector, handled);
    if (payload.kind == ObjectKind::Exception)
        return dispatchExceptionMessage(frame, receiver, payload, selector,
                                        handled);
    if (payload.kind == ObjectKind::Scanner)
        return dispatchScannerMessage(frame, receiver, payload, selector,
                                      handled);
    if (payload.kind == ObjectKind::PropertyListSerialization)
        return dispatchClassMessage(frame, payload.kind, receiver, selector,
                                    handled);
    if (payload.kind == ObjectKind::IndexSet) {
        handled = true;
        if (selector == "init" || selector == "copy" ||
            selector == "copyWithZone:" || selector == "mutableCopy" ||
            selector == "mutableCopyWithZone:") {
            frame.generalPurpose[0] = selector.starts_with("mutableCopy") ||
                    selector.starts_with("mutableCopyWith")
                ? createIndexSet(payload.values, true) : receiver;
            return core::Status::ok();
        }
        if (selector == "count") {
            frame.generalPurpose[0] = payload.values.size();
            return core::Status::ok();
        }
        if (selector == "containsIndex:") {
            const uint64_t index = frame.generalPurpose[2];
            frame.generalPurpose[0] =
                std::find(payload.values.begin(), payload.values.end(), index) !=
                        payload.values.end() ? 1U : 0U;
            return core::Status::ok();
        }
        if (selector == "firstIndex" || selector == "lastIndex") {
            frame.generalPurpose[0] = payload.values.empty()
                ? kNSNotFound
                : (selector == "firstIndex" ? payload.values.front()
                                            : payload.values.back());
            return core::Status::ok();
        }
        if (selector == "addIndex:" || selector == "removeIndex:") {
            const uint64_t index = frame.generalPurpose[2];
            std::lock_guard lock(state().mutex);
            if (const auto found = state().objects.find(receiver);
                found != state().objects.end() &&
                found->second.kind == ObjectKind::IndexSet) {
                auto& values = found->second.values;
                if (selector == "addIndex:") {
                    if (std::find(values.begin(), values.end(), index) == values.end()) {
                        values.push_back(index);
                        std::sort(values.begin(), values.end());
                    }
                } else {
                    values.erase(std::remove(values.begin(), values.end(), index),
                                 values.end());
                }
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "enumerateIndexesUsingBlock:") {
            const uint64_t block = frame.generalPurpose[2];
            if (block == 0) return core::Status::ok();
            uint64_t* stop = acquireEnumerationStop();
            if (stop == nullptr) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "NSIndexSet enumeration nesting is too deep");
            }
            struct StopGuard {
                uint64_t* slot;
                ~StopGuard() { releaseEnumerationStop(slot); }
            } guard{stop};
            for (const uint64_t index : payload.values) {
                std::array<uint64_t, 8> arguments{};
                arguments[0] = index;
                arguments[1] = reinterpret_cast<uint64_t>(stop);
                uint64_t ignored = 0;
                const auto status = invokeFoundationGuestBlock(
                    frame, block, arguments, 2, ignored);
                if (!status) return status;
                if (*stop != 0) break;
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
        handled = true;
    }
    return core::Status::ok();
}

namespace {

double laneDouble(const exec::AArch64GuestServiceCallFrame& frame, size_t index) {
    double value = 0.0;
    std::memcpy(&value, &frame.vectors[index][0], sizeof(value));
    return value;
}

void setLaneDouble(exec::AArch64GuestServiceCallFrame& frame, size_t index,
                   double value) {
    std::memcpy(&frame.vectors[index][0], &value, sizeof(value));
    frame.vectors[index][1] = 0;
}

struct FoundationPoint {
    double x = 0.0;
    double y = 0.0;
};

struct FoundationSize {
    double width = 0.0;
    double height = 0.0;
};

struct FoundationRect {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

FoundationPoint readFoundationPoint(
    const exec::AArch64GuestServiceCallFrame& frame, size_t base = 0) {
    return {laneDouble(frame, base), laneDouble(frame, base + 1)};
}

void writeFoundationPoint(exec::AArch64GuestServiceCallFrame& frame,
                          const FoundationPoint& point, size_t base = 0) {
    setLaneDouble(frame, base, point.x);
    setLaneDouble(frame, base + 1, point.y);
}

FoundationSize readFoundationSize(
    const exec::AArch64GuestServiceCallFrame& frame, size_t base = 0) {
    return {laneDouble(frame, base), laneDouble(frame, base + 1)};
}

FoundationRect readFoundationRect(
    const exec::AArch64GuestServiceCallFrame& frame, size_t base = 0) {
    return {laneDouble(frame, base), laneDouble(frame, base + 1),
            laneDouble(frame, base + 2), laneDouble(frame, base + 3)};
}

void writeFoundationRect(exec::AArch64GuestServiceCallFrame& frame,
                         const FoundationRect& rect, size_t base = 0) {
    setLaneDouble(frame, base, rect.x);
    setLaneDouble(frame, base + 1, rect.y);
    setLaneDouble(frame, base + 2, rect.width);
    setLaneDouble(frame, base + 3, rect.height);
}

core::Status writeFoundationGuest(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    const void* value, size_t size, std::string_view label) {
    if (address == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   std::string(label) + " is null");
    }
    auto* out = writableGuestBytes(frame, address, size);
    if (out == nullptr) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   std::string(label) + " is unmapped");
    }
    std::memcpy(out, value, size);
    return core::Status::ok();
}

std::string formatFoundationValue(double value) {
    char text[64] = {};
    std::snprintf(text, sizeof(text), "%.16g", value);
    return text;
}

uint64_t createFoundationString(std::string text) {
    return createString(std::move(text));
}

std::string describeFoundationLogArgument(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t token) {
    if (token == 0) return "(null)";
    std::string text;
    if (win32FoundationStringValue(frame, token, text)) return text;
    // NSError and other NSObject values print their -description in format
    // arguments; resolving it keeps diagnostics readable instead of printing a
    // bare pointer.
    uint64_t hostClass = 0;
    uint64_t guestIsa = 0;
    const bool isHostObject = objc::windowsHostObjectClass(token, hostClass);
    const bool isGuestObject =
        !isHostObject && readGuestScalar(frame, token, guestIsa) && guestIsa != 0;
    for (const std::string_view name :
         {"description", "localizedDescription", "localizedFailureReason",
          "localizedRecoverySuggestion"}) {
        const uint64_t selector = objc::internSelector(name);
        uint64_t result = 0;
        bool invoked = false;
        if (isGuestObject) {
            const auto method = objc::resolveMethod(guestIsa, selector, false);
            if (!method.has_value() || method->implementation == 0 ||
                method->blockImplementation != 0) {
                continue;
            }
            std::array<uint64_t, 8> arguments{};
            arguments[0] = token;
            arguments[1] = selector;
            invoked = static_cast<bool>(invokeFoundationGuestFunction(
                method->implementation, arguments, 2, result));
        } else {
            const auto method = objc::resolveWindowsHostMethod(token, selector);
            if (!method.has_value()) continue;
            if (method->blockImplementation != 0) {
                std::array<uint64_t, 8> userArguments{};
                userArguments[0] = token;
                invoked = static_cast<bool>(invokeFoundationGuestBlock(
                    frame, method->blockImplementation, userArguments, 1, result));
            } else if (method->implementation != 0) {
                std::array<uint64_t, 8> arguments{};
                arguments[0] = token;
                arguments[1] = selector;
                invoked = static_cast<bool>(invokeFoundationGuestFunction(
                    method->implementation, arguments, 2, result));
            }
        }
        if (invoked && result != 0 && result != token &&
            win32FoundationStringValue(frame, result, text)) {
            return text;
        }
    }
    std::string className;
    if (isHostObject) {
        (void)objc::windowsRuntimeClassName(hostClass, className);
    } else if (guestIsa != 0) {
        (void)objc::windowsRuntimeClassName(guestIsa, className);
    }
    char buffer[160]{};
    std::snprintf(buffer, sizeof(buffer), "<%s 0x%llx>",
                  className.empty() ? "object" : className.c_str(),
                  static_cast<unsigned long long>(token));
    return buffer;
}

std::string formatFoundationLog(
    const exec::AArch64GuestServiceCallFrame& frame,
    std::string_view format, uint64_t firstArgumentAddress) {
    std::string out;
    out.reserve(format.size() + 32);
    size_t nextArgument = 0;
    // Darwin arm64 variadic arguments are passed in 8-byte stack slots, not in
    // the general-purpose argument registers.
    const auto takeArgument = [&]() -> uint64_t {
        const uint64_t address =
            firstArgumentAddress + static_cast<uint64_t>(nextArgument) * 8U;
        ++nextArgument;
        if (firstArgumentAddress == 0) return 0;
        if (const auto* bytes = readableGuestBytes(frame, address, 8);
            bytes != nullptr) {
            uint64_t value = 0;
            std::memcpy(&value, bytes, sizeof(value));
            return value;
        }
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(reinterpret_cast<const void*>(address), &info,
                         sizeof(info)) != 0 &&
            info.State == MEM_COMMIT &&
            (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) == 0) {
            uint64_t value = 0;
            std::memcpy(&value, reinterpret_cast<const void*>(address),
                        sizeof(value));
            return value;
        }
        return 0;
    };
    for (size_t index = 0; index < format.size();) {
        if (format[index] != '%') {
            out.push_back(format[index++]);
            continue;
        }
        if (index + 1 < format.size() && format[index + 1] == '%') {
            out.push_back('%');
            index += 2;
            continue;
        }
        const size_t specStart = index;
        size_t cursor = index + 1;
        while (cursor < format.size() &&
               std::strchr("-+ #0'", format[cursor]) != nullptr) {
            ++cursor;
        }
        if (cursor < format.size() && format[cursor] == '*') {
            (void)takeArgument();
            ++cursor;
        } else {
            while (cursor < format.size() &&
                   std::isdigit(static_cast<unsigned char>(format[cursor]))) {
                ++cursor;
            }
        }
        if (cursor < format.size() && format[cursor] == '.') {
            ++cursor;
            while (cursor < format.size() &&
                   std::isdigit(static_cast<unsigned char>(format[cursor]))) {
                ++cursor;
            }
        }
        if (cursor < format.size() && format[cursor] == '{') {
            while (cursor < format.size() && format[cursor] != '}') ++cursor;
            if (cursor < format.size()) ++cursor;
        }
        bool wide = false;
        while (cursor < format.size() &&
               (format[cursor] == 'l' || format[cursor] == 'h' ||
                format[cursor] == 'z' || format[cursor] == 't' ||
                format[cursor] == 'j')) {
            if (format[cursor] != 'h') wide = true;
            ++cursor;
        }
        if (cursor >= format.size()) {
            out.append(format.substr(index));
            break;
        }
        const char conversion = format[cursor++];
        const std::string rawSpec(format.substr(specStart, cursor - specStart));
        index = cursor;
        if (conversion == '@') {
            const uint64_t argument = takeArgument();
            out.append(describeFoundationLogArgument(frame, argument));
            continue;
        }
        if (conversion == 's') {
            const uint64_t pointer = takeArgument();
            std::string value;
            if (pointer != 0 &&
                readFoundationGuestCString(frame, pointer, value)) {
                out.append(value);
            } else {
                out.append(pointer == 0 ? "(null)" : "<bad-string>");
            }
            continue;
        }
        if (conversion == 'd' || conversion == 'i' || conversion == 'u' ||
            conversion == 'x' || conversion == 'X' || conversion == 'o') {
            const uint64_t raw = takeArgument();
            char buffer[64]{};
            const bool signedConversion =
                conversion == 'd' || conversion == 'i';
            if (signedConversion) {
                const long long value = wide
                    ? static_cast<long long>(raw)
                    : static_cast<long long>(static_cast<int32_t>(raw));
                std::snprintf(buffer, sizeof(buffer), "%lld", value);
            } else {
                const unsigned long long value = wide
                    ? static_cast<unsigned long long>(raw)
                    : static_cast<unsigned long long>(static_cast<uint32_t>(raw));
                if (conversion == 'u')
                    std::snprintf(buffer, sizeof(buffer), "%llu", value);
                else if (conversion == 'x')
                    std::snprintf(buffer, sizeof(buffer), "%llx", value);
                else if (conversion == 'X')
                    std::snprintf(buffer, sizeof(buffer), "%llX", value);
                else
                    std::snprintf(buffer, sizeof(buffer), "%llo", value);
            }
            out.append(buffer);
            continue;
        }
        if (conversion == 'p') {
            const uint64_t raw = takeArgument();
            char buffer[64]{};
            std::snprintf(buffer, sizeof(buffer), "0x%llx",
                          static_cast<unsigned long long>(raw));
            out.append(buffer);
            continue;
        }
        out.append(rawSpec);
    }
    return out;
}

}  // namespace

core::Status bindWin32FoundationFunction(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    const auto symbol = bareSymbol(symbolName);

    if (symbol == "NSPageSize") {
        handled = true;
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = kFoundationPageSize;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "NSRoundUpToMultipleOfPageSize" ||
        symbol == "NSRoundDownToMultipleOfPageSize") {
        handled = true;
        const bool roundUp = symbol == "NSRoundUpToMultipleOfPageSize";
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [roundUp](auto& frame) {
                const uint64_t bytes = frame.generalPurpose[0];
                frame.generalPurpose[0] = roundUp
                    ? (bytes + kFoundationPageSize - 1U) &
                          ~(kFoundationPageSize - 1U)
                    : bytes & ~(kFoundationPageSize - 1U);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "NSCopyMemoryPages") {
        handled = true;
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [](auto& frame) {
                const auto count = static_cast<size_t>(frame.generalPurpose[2]);
                if (count == 0) return core::Status::ok();
                const auto* source =
                    readableGuestBytes(frame, frame.generalPurpose[0], count);
                auto* destination =
                    writableGuestBytes(frame, frame.generalPurpose[1], count);
                if (source == nullptr || destination == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "NSCopyMemoryPages range is not mapped");
                }
                std::memcpy(destination, source, count);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "NSLog" || symbol == "NSLogv") {
        handled = true;
        // Darwin arm64 passes variadic arguments in stack slots. NSLogv
        // receives the va_list as a pointer to those slots in x1.
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [symbol](auto& frame) {
                std::string format;
                if (win32FoundationStringValue(
                        frame, frame.generalPurpose[0], format)) {
                    const uint64_t argumentAddress =
                        symbol == "NSLogv" ? frame.generalPurpose[1]
                                           : frame.stackPointer;
                    const std::string formatted = formatFoundationLog(
                        frame, format, argumentAddress);
                    std::fprintf(stderr, "%s\n", formatted.c_str());
                    std::fflush(stderr);
                }
                return core::Status::ok();
            }, guestAddress);
    }
    constexpr std::string_view kDecimalFunctions[] = {
        "NSDecimalAdd",       "NSDecimalSubtract", "NSDecimalMultiply",
        "NSDecimalDivide",    "NSDecimalPower",    "NSDecimalCompare",
        "NSDecimalCompact",   "NSDecimalString",
    };
    {
        const auto decimal = std::find(std::begin(kDecimalFunctions),
                                       std::end(kDecimalFunctions), symbol);
        if (decimal != std::end(kDecimalFunctions)) {
            handled = true;
            const std::string name(*decimal);
            return bindWin32ProviderCall(
                "Foundation", symbolName, bridge,
                [name](auto&) {
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        "Foundation decimal arithmetic is not implemented on "
                        "Win32: " + name);
                }, guestAddress);
        }
    }

    // ---- Geometry helpers --------------------------------------------------
    const auto geometryResult = [&](auto handler) -> core::Status {
        handled = true;
        return bindWin32ProviderCall("Foundation", symbolName, bridge,
                                     std::move(handler), guestAddress);
    };
    if (symbol == "NSEqualPoints") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationPoint(frame, 0);
            const auto b = readFoundationPoint(frame, 2);
            frame.generalPurpose[0] = (a.x == b.x && a.y == b.y) ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSEqualSizes") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationSize(frame, 0);
            const auto b = readFoundationSize(frame, 2);
            frame.generalPurpose[0] =
                (a.width == b.width && a.height == b.height) ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSEqualRects") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            frame.generalPurpose[0] = (a.x == b.x && a.y == b.y &&
                                       a.width == b.width &&
                                       a.height == b.height) ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSEdgeInsetsEqual") {
        return geometryResult([](auto& frame) {
            for (size_t index = 0; index < 4; ++index) {
                if (laneDouble(frame, index) != laneDouble(frame, index + 4)) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
            }
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        });
    }
    if (symbol == "NSContainsRect") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            const bool contained = b.width > 0 && b.height > 0 &&
                a.width > 0 && a.height > 0 &&
                b.x >= a.x && b.y >= a.y &&
                b.x + b.width <= a.x + a.width &&
                b.y + b.height <= a.y + a.height;
            frame.generalPurpose[0] = contained ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSDivideRect") {
        return geometryResult([](auto& frame) {
            const auto in = readFoundationRect(frame, 0);
            const uint64_t slicePtr = frame.generalPurpose[0];
            const uint64_t remainderPtr = frame.generalPurpose[1];
            const double amount = laneDouble(frame, 4);
            const uint32_t edge = static_cast<uint32_t>(frame.generalPurpose[2]);
            FoundationRect slice = in;
            FoundationRect remainder = in;
            if (edge == 0) {  // NSMinXEdge
                slice = {in.x, in.y, amount, in.height};
                remainder = {in.x + amount, in.y, in.width - amount, in.height};
            } else if (edge == 1) {  // NSMinYEdge
                slice = {in.x, in.y, in.width, amount};
                remainder = {in.x, in.y + amount, in.width, in.height - amount};
            } else if (edge == 2) {  // NSMaxXEdge
                slice = {in.x + in.width - amount, in.y, amount, in.height};
                remainder = {in.x, in.y, in.width - amount, in.height};
            } else {  // NSMaxYEdge
                slice = {in.x, in.y + in.height - amount, in.width, amount};
                remainder = {in.x, in.y, in.width, in.height - amount};
            }
            const double sliceValues[4] = {slice.x, slice.y, slice.width, slice.height};
            const double remainderValues[4] = {remainder.x, remainder.y,
                                               remainder.width, remainder.height};
            auto status = writeFoundationGuest(frame, slicePtr, sliceValues, 32,
                                               "NSDivideRect slice");
            if (!status) return status;
            status = writeFoundationGuest(frame, remainderPtr, remainderValues, 32,
                                          "NSDivideRect remainder");
            if (!status) return status;
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }
    if (symbol == "NSInsetRect" || symbol == "NSOffsetRect") {
        return geometryResult([symbol](auto& frame) {
            auto rect = readFoundationRect(frame, 0);
            const double dx = laneDouble(frame, 4);
            const double dy = laneDouble(frame, 5);
            if (symbol == "NSInsetRect") {
                rect.x += dx; rect.y += dy;
                rect.width -= 2.0 * dx; rect.height -= 2.0 * dy;
            } else {
                rect.x += dx; rect.y += dy;
            }
            writeFoundationRect(frame, rect, 0);
            return core::Status::ok();
        });
    }
    if (symbol == "NSIntegralRect" || symbol == "NSIntegralRectWithOptions") {
        return geometryResult([symbol](auto& frame) {
            auto rect = readFoundationRect(frame, 0);
            if (rect.width <= 0 || rect.height <= 0) {
                writeFoundationRect(frame, {0, 0, 0, 0}, 0);
                return core::Status::ok();
            }
            const double minX = std::floor(rect.x);
            const double minY = std::floor(rect.y);
            const double maxX = std::ceil(rect.x + rect.width);
            const double maxY = std::ceil(rect.y + rect.height);
            writeFoundationRect(frame, {minX, minY, maxX - minX, maxY - minY}, 0);
            return core::Status::ok();
        });
    }
    if (symbol == "NSIntersectionRange") {
        return geometryResult([](auto& frame) {
            const uint64_t loc1 = frame.generalPurpose[0];
            const uint64_t len1 = frame.generalPurpose[1];
            const uint64_t loc2 = frame.generalPurpose[2];
            const uint64_t len2 = frame.generalPurpose[3];
            const uint64_t start = (std::max)(loc1, loc2);
            const uint64_t end1 = loc1 + len1;
            const uint64_t end2 = loc2 + len2;
            const uint64_t end = (std::min)(end1, end2);
            if (start >= end) {
                frame.generalPurpose[0] = 0;
                frame.generalPurpose[1] = 0;
            } else {
                frame.generalPurpose[0] = start;
                frame.generalPurpose[1] = end - start;
            }
            return core::Status::ok();
        });
    }
    if (symbol == "NSUnionRange") {
        return geometryResult([](auto& frame) {
            const uint64_t loc1 = frame.generalPurpose[0];
            const uint64_t len1 = frame.generalPurpose[1];
            const uint64_t loc2 = frame.generalPurpose[2];
            const uint64_t len2 = frame.generalPurpose[3];
            if (len1 == 0) {
                frame.generalPurpose[0] = loc2;
                frame.generalPurpose[1] = len2;
                return core::Status::ok();
            }
            if (len2 == 0) {
                frame.generalPurpose[0] = loc1;
                frame.generalPurpose[1] = len1;
                return core::Status::ok();
            }
            const uint64_t start = (std::min)(loc1, loc2);
            const uint64_t end = (std::max)(loc1 + len1, loc2 + len2);
            frame.generalPurpose[0] = start;
            frame.generalPurpose[1] = end - start;
            return core::Status::ok();
        });
    }
    if (symbol == "NSIntersectionRect") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            const double minX = (std::max)(a.x, b.x);
            const double minY = (std::max)(a.y, b.y);
            const double maxX = (std::min)(a.x + a.width, b.x + b.width);
            const double maxY = (std::min)(a.y + a.height, b.y + b.height);
            if (maxX <= minX || maxY <= minY) {
                writeFoundationRect(frame, {0, 0, 0, 0}, 0);
            } else {
                writeFoundationRect(frame, {minX, minY, maxX - minX, maxY - minY}, 0);
            }
            return core::Status::ok();
        });
    }
    if (symbol == "NSUnionRect") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            if (a.width <= 0 || a.height <= 0) {
                writeFoundationRect(frame, b, 0);
                return core::Status::ok();
            }
            if (b.width <= 0 || b.height <= 0) {
                writeFoundationRect(frame, a, 0);
                return core::Status::ok();
            }
            const double minX = (std::min)(a.x, b.x);
            const double minY = (std::min)(a.y, b.y);
            const double maxX = (std::max)(a.x + a.width, b.x + b.width);
            const double maxY = (std::max)(a.y + a.height, b.y + b.height);
            writeFoundationRect(frame, {minX, minY, maxX - minX, maxY - minY}, 0);
            return core::Status::ok();
        });
    }
    if (symbol == "NSIntersectsRect") {
        return geometryResult([](auto& frame) {
            const auto a = readFoundationRect(frame, 0);
            const auto b = readFoundationRect(frame, 4);
            const bool intersects = a.width > 0 && a.height > 0 &&
                b.width > 0 && b.height > 0 &&
                a.x < b.x + b.width && b.x < a.x + a.width &&
                a.y < b.y + b.height && b.y < a.y + a.height;
            frame.generalPurpose[0] = intersects ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSIsEmptyRect") {
        return geometryResult([](auto& frame) {
            const auto rect = readFoundationRect(frame, 0);
            frame.generalPurpose[0] =
                (rect.width <= 0 || rect.height <= 0) ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSPointInRect" || symbol == "NSMouseInRect") {
        return geometryResult([symbol](auto& frame) {
            const auto point = readFoundationPoint(frame, 0);
            const auto rect = readFoundationRect(frame, 2);
            const bool inside = rect.width > 0 && rect.height > 0 &&
                point.x >= rect.x && point.x < rect.x + rect.width &&
                point.y >= rect.y && point.y < rect.y + rect.height;
            frame.generalPurpose[0] = inside ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromPoint" || symbol == "NSStringFromSize") {
        return geometryResult([symbol](auto& frame) {
            const auto point = readFoundationPoint(frame, 0);
            const std::string text = symbol == "NSStringFromPoint"
                ? "{" + formatFoundationValue(point.x) + ", " +
                      formatFoundationValue(point.y) + "}"
                : "{" + formatFoundationValue(point.x) + ", " +
                      formatFoundationValue(point.y) + "}";
            frame.generalPurpose[0] = createFoundationString(text);
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromRect") {
        return geometryResult([](auto& frame) {
            const auto rect = readFoundationRect(frame, 0);
            const std::string text =
                "{{" + formatFoundationValue(rect.x) + ", " +
                formatFoundationValue(rect.y) + "}, {" +
                formatFoundationValue(rect.width) + ", " +
                formatFoundationValue(rect.height) + "}}";
            frame.generalPurpose[0] = createFoundationString(text);
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromRange") {
        return geometryResult([](auto& frame) {
            const std::string text =
                "{" + std::to_string(frame.generalPurpose[0]) + ", " +
                std::to_string(frame.generalPurpose[1]) + "}";
            frame.generalPurpose[0] = createFoundationString(text);
            return core::Status::ok();
        });
    }
    if (symbol == "NSPointFromString" || symbol == "NSRectFromString" ||
        symbol == "NSRangeFromString") {
        return geometryResult([symbol](auto& frame) {
            std::string text;
            (void)win32FoundationStringValue(frame, frame.generalPurpose[0], text);
            if (symbol == "NSPointFromString") {
                double x = 0, y = 0;
                std::sscanf(text.c_str(), " { %lf , %lf }", &x, &y);
                writeFoundationPoint(frame, {x, y}, 0);
            } else if (symbol == "NSRectFromString") {
                double x = 0, y = 0, w = 0, h = 0;
                std::sscanf(text.c_str(), " { { %lf , %lf } , { %lf , %lf } }",
                            &x, &y, &w, &h);
                writeFoundationRect(frame, {x, y, w, h}, 0);
            } else {
                unsigned long long location = 0, length = 0;
                std::sscanf(text.c_str(), " { %llu , %llu }", &location, &length);
                frame.generalPurpose[0] = location;
                frame.generalPurpose[1] = length;
            }
            return core::Status::ok();
        });
    }

    // ---- Foundation C helpers ----------------------------------------------
    if (symbol == "NSStringFromSelector") {
        return geometryResult([](auto& frame) {
            const auto name = objc::selectorName(frame.generalPurpose[0]);
            frame.generalPurpose[0] = createFoundationString(std::string(name));
            return core::Status::ok();
        });
    }
    if (symbol == "NSSelectorFromString") {
        return geometryResult([](auto& frame) {
            std::string name;
            if (!win32FoundationStringValue(frame, frame.generalPurpose[0], name)) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = objc::internSelector(name);
            return core::Status::ok();
        });
    }
    if (symbol == "NSClassFromString") {
        return geometryResult([](auto& frame) {
            std::string name;
            if (!win32FoundationStringValue(frame, frame.generalPurpose[0], name) ||
                name.empty()) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (void* cls = objc::nativeClass(name); cls != nullptr) {
                frame.generalPurpose[0] = reinterpret_cast<uint64_t>(cls);
                return core::Status::ok();
            }
            const auto addr = objc::classAddress(name);
            frame.generalPurpose[0] = addr.value_or(0);
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromProtocol") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = createFoundationString("");
            return core::Status::ok();
        });
    }
    if (symbol == "NSStringFromClass") {
        // Handled below by the original branch.
    } else if (symbol == "NSFullUserName" || symbol == "NSUserName") {
        return geometryResult([symbol](auto& frame) {
            const char* user = std::getenv("USER");
            if (user == nullptr || *user == '\0') user = std::getenv("USERNAME");
            if (user == nullptr || *user == '\0') user = "mobile";
            frame.generalPurpose[0] = createFoundationString(user);
            return core::Status::ok();
        });
    }
    if (symbol == "NSHomeDirectory" || symbol == "NSOpenStepRootDirectory" ||
        symbol == "NSHomeDirectoryForUser") {
        return geometryResult([symbol](auto& frame) {
            if (symbol == "NSOpenStepRootDirectory") {
                frame.generalPurpose[0] = createFoundationString("/");
                return core::Status::ok();
            }
            std::string requested;
            if (symbol == "NSHomeDirectoryForUser") {
                if (!win32FoundationStringValue(frame, frame.generalPurpose[0], requested))
                    requested.clear();
                const char* user = std::getenv("USERNAME");
                if (user == nullptr) user = "mobile";
                if (!requested.empty() && requested != user &&
                    requested != "mobile" && requested != "root") {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
            }
            frame.generalPurpose[0] = createFoundationString(guestHome());
            return core::Status::ok();
        });
    }
    if (symbol == "NSGetUncaughtExceptionHandler" ||
        symbol == "NSSetUncaughtExceptionHandler") {
        return geometryResult([symbol](auto& frame) {
            std::lock_guard lock(state().mutex);
            if (symbol == "NSSetUncaughtExceptionHandler") {
                state().uncaughtExceptionHandler = frame.generalPurpose[0];
                frame.generalPurpose[0] = 0;
            } else {
                frame.generalPurpose[0] = state().uncaughtExceptionHandler;
            }
            return core::Status::ok();
        });
    }
    if (symbol == "NSAllocateObject") {
        return geometryResult([](auto& frame) {
            const uint64_t classToken = frame.generalPurpose[0];
            void* object = nullptr;
            if (objc::isWindowsHostClass(reinterpret_cast<void*>(classToken))) {
                object = objc::createWindowsHostObject(
                    reinterpret_cast<void*>(classToken));
            } else {
                object = objc::createWindowsGuestObject(classToken);
            }
            frame.generalPurpose[0] = reinterpret_cast<uint64_t>(object);
            return core::Status::ok();
        });
    }
    if (symbol == "NSLoadedClasses") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = createArray({});
            return core::Status::ok();
        });
    }
    if (symbol == "NSFileTypeForHFSTypeCode") {
        return geometryResult([](auto& frame) {
            const uint32_t code = static_cast<uint32_t>(frame.generalPurpose[0]);
            const char chars[4] = {static_cast<char>((code >> 24) & 0xFF),
                                   static_cast<char>((code >> 16) & 0xFF),
                                   static_cast<char>((code >> 8) & 0xFF),
                                   static_cast<char>(code & 0xFF)};
            bool printable = true;
            for (const char ch : chars) {
                if (ch < 0x20 || ch > 0x7E) { printable = false; break; }
            }
            std::string text;
            if (printable) {
                text = "'";
                text.append(chars, 4);
                text += "'";
            }
            frame.generalPurpose[0] = createFoundationString(text);
            return core::Status::ok();
        });
    }
    if (symbol == "NSDefaultMallocZone") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = allocateNamedDataBlock("NSDefaultMallocZone", 8);
            return core::Status::ok();
        });
    }
    if (symbol == "NSZoneMalloc") {
        return geometryResult([](auto& frame) {
            const size_t size = static_cast<size_t>(frame.generalPurpose[1]);
            uint64_t address = 0;
            {
                std::lock_guard lock(state().mutex);
                address = allocateDataBlockLocked(size == 0 ? 1 : size);
            }
            frame.generalPurpose[0] = address;
            return core::Status::ok();
        });
    }
    if (symbol == "NSZoneFree") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }
    if (symbol == "_NSDictionaryOfVariableBindings") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = createDictionary({});
            return core::Status::ok();
        });
    }
    if (symbol == "_NSErrorWithFilePathErrnoAndVariant" ||
        symbol == "_NSMethodExceptionProem") {
        return geometryResult([](auto& frame) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }

    // ---- Map tables / hash tables ------------------------------------------
    if (symbol == "NSCreateMapTable") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const uint64_t token = state().nextMapTableToken++;
            state().mapTables.emplace(token, MapTableState{});
            frame.generalPurpose[0] = token;
            return core::Status::ok();
        });
    }
    if (symbol == "NSCountMapTable") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const auto found = state().mapTables.find(frame.generalPurpose[0]);
            frame.generalPurpose[0] =
                found == state().mapTables.end() ? 0 : found->second.entries.size();
            return core::Status::ok();
        });
    }
    if (symbol == "NSMapGet" || symbol == "NSHashGet") {
        return geometryResult([](auto& frame) {
            const uint64_t tableToken = frame.generalPurpose[0];
            const uint64_t key = frame.generalPurpose[1];
            std::lock_guard lock(state().mutex);
            const auto table = state().mapTables.find(tableToken);
            uint64_t result = 0;
            if (table != state().mapTables.end()) {
                for (const auto& entry : table->second.entries) {
                    if (entry.first == key) { result = entry.second; break; }
                }
            }
            frame.generalPurpose[0] = result;
            return core::Status::ok();
        });
    }
    if (symbol == "NSMapInsert" || symbol == "NSMapInsertKnownAbsent" ||
        symbol == "NSMapInsertIfAbsent" || symbol == "NSHashInsert" ||
        symbol == "NSHashInsertKnownAbsent") {
        return geometryResult([symbol](auto& frame) {
            const uint64_t tableToken = frame.generalPurpose[0];
            const uint64_t key = frame.generalPurpose[1];
            const uint64_t value = symbol.starts_with("NSHash")
                ? key : frame.generalPurpose[2];
            std::lock_guard lock(state().mutex);
            auto& table = state().mapTables[tableToken];
            uint64_t old = 0;
            bool found = false;
            for (auto& entry : table.entries) {
                if (entry.first == key) { old = entry.second; found = true; break; }
            }
            if (!found) {
                table.entries.emplace_back(key, value);
            } else if (symbol == "NSMapInsert" ||
                       symbol == "NSMapInsertKnownAbsent" ||
                       symbol == "NSHashInsert") {
                for (auto& entry : table.entries) {
                    if (entry.first == key) { entry.second = value; break; }
                }
            }
            if (symbol == "NSMapInsertIfAbsent") {
                frame.generalPurpose[0] = found ? old : 0;
            } else {
                frame.generalPurpose[0] = 0;
            }
            return core::Status::ok();
        });
    }
    if (symbol == "NSMapRemove") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const auto table = state().mapTables.find(frame.generalPurpose[0]);
            if (table != state().mapTables.end()) {
                auto& entries = table->second.entries;
                entries.erase(std::remove_if(entries.begin(), entries.end(),
                    [&](const auto& entry) {
                        return entry.first == frame.generalPurpose[1];
                    }), entries.end());
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }
    if (symbol == "NSResetMapTable") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const auto table = state().mapTables.find(frame.generalPurpose[0]);
            if (table != state().mapTables.end()) table->second.entries.clear();
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }
    if (symbol == "NSAllMapTableKeys") {
        return geometryResult([](auto& frame) {
            std::vector<uint64_t> keys;
            {
                std::lock_guard lock(state().mutex);
                const auto table = state().mapTables.find(frame.generalPurpose[0]);
                if (table != state().mapTables.end()) {
                    for (const auto& entry : table->second.entries)
                        keys.push_back(entry.first);
                }
            }
            frame.generalPurpose[0] = createArray(std::move(keys));
            return core::Status::ok();
        });
    }
    if (symbol == "NSEnumerateMapTable") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            const uint64_t token = state().nextMapEnumeratorToken++;
            state().mapEnumerators.emplace(token,
                MapEnumeratorState{frame.generalPurpose[0], 0});
            frame.generalPurpose[0] = token;
            return core::Status::ok();
        });
    }
    if (symbol == "NSNextMapEnumeratorPair") {
        return geometryResult([](auto& frame) {
            const uint64_t token = frame.generalPurpose[0];
            const uint64_t keyOut = frame.generalPurpose[1];
            const uint64_t valueOut = frame.generalPurpose[2];
            uint64_t key = 0, value = 0;
            bool found = false;
            {
                std::lock_guard lock(state().mutex);
                const auto enumerator = state().mapEnumerators.find(token);
                if (enumerator != state().mapEnumerators.end()) {
                    const auto table = state().mapTables.find(enumerator->second.table);
                    if (table != state().mapTables.end() &&
                        enumerator->second.index < table->second.entries.size()) {
                        const auto& entry =
                            table->second.entries[enumerator->second.index++];
                        key = entry.first;
                        value = entry.second;
                        found = true;
                    }
                }
            }
            if (found) {
                if (keyOut != 0) {
                    auto* out = writableGuestBytes(frame, keyOut, 8);
                    if (out != nullptr) std::memcpy(out, &key, 8);
                }
                if (valueOut != 0) {
                    auto* out = writableGuestBytes(frame, valueOut, 8);
                    if (out != nullptr) std::memcpy(out, &value, 8);
                }
            }
            frame.generalPurpose[0] = found ? 1U : 0U;
            return core::Status::ok();
        });
    }
    if (symbol == "NSEndMapTableEnumeration") {
        return geometryResult([](auto& frame) {
            std::lock_guard lock(state().mutex);
            state().mapEnumerators.erase(frame.generalPurpose[0]);
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        });
    }

    if (symbol != "NSSearchPathForDirectoriesInDomains" &&
        symbol != "NSTemporaryDirectory" &&
        symbol != "NSStringFromClass") {
        handled = false;
        guestAddress = 0;
        return core::Status::ok();
    }

    handled = true;
    if (symbol == "NSStringFromClass") {
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [](auto& frame) {
                const uint64_t clsToken = frame.generalPurpose[0];
                {
                    std::lock_guard lock(state().mutex);
                    if (const auto cached = state().classNameStrings.find(clsToken);
                        cached != state().classNameStrings.end()) {
                        frame.generalPurpose[0] = cached->second;
                        return core::Status::ok();
                    }
                }
                std::string className;
                if (!objc::windowsRuntimeClassName(clsToken, className) ||
                    className.empty()) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
                const uint64_t string = createString(std::move(className));
                if (string == 0) {
                    return core::Status::error(core::StatusCode::InternalError,
                                               "Foundation class-name allocation failed");
                }
                {
                    std::lock_guard lock(state().mutex);
                    state().classNameStrings.emplace(clsToken, string);
                }
                frame.generalPurpose[0] = string;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "NSTemporaryDirectory") {
        return bindWin32ProviderCall(
            "Foundation", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = createString("/tmp/");
                if (frame.generalPurpose[0] == 0) {
                    return core::Status::error(
                        core::StatusCode::InternalError,
                        "Foundation temporary-directory allocation failed");
                }
                return core::Status::ok();
            }, guestAddress);
    }
    return bindWin32ProviderCall(
        "Foundation", symbolName, bridge,
        [](auto& frame) {
            const uint64_t directory = frame.generalPurpose[0];
            const uint64_t domains = frame.generalPurpose[1];
            const bool expandTilde = frame.generalPurpose[2] != 0;
            frame.generalPurpose[0] =
                makeSearchPaths(directory, domains, expandTilde);
            if (frame.generalPurpose[0] == 0) {
                return core::Status::error(
                    core::StatusCode::InternalError,
                    "Foundation search path allocation failed");
            }
            return core::Status::ok();
        }, guestAddress);
}

}  // namespace mosaic::runtime::detail

#endif
