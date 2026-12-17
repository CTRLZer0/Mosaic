#include <mosaic/runtime/ApplicationRuntime.h>

#include <dlfcn.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <thread>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <mosaic/core/Log.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/DynarmicExecutionProvider.h>
#include <mosaic/exec/GuestStack.h>
#include <mosaic/exec/DarwinBridgeABI.h>
#include <mosaic/exec/NativeJITProvider.h>
#include <mosaic/exec/ScriptedRegions.h>
#include <mosaic/aot/AOTImage.h>
#include <mosaic/foundation/FoundationOverlay.h>
#include <mosaic/loader/AppleProtectedImageMaterializer.h>
#include <mosaic/objc/RuntimeBridge.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <mosaic/objc/WindowsHostRuntime.h>
#endif
#include <mosaic/platform/Environment.h>
#include <mosaic/platform/Process.h>
#include <mosaic/runtime/ServiceContractBridge.h>
#include <mosaic/xpc/GuestIPC.h>

#include "ThreadLocalVariables.h"
#include "ApplicationRuntimeTrace.h"
#include "GuestMemoryMapping.h"
#if defined(_WIN32)
#include "DynamicGuestExecutionState.h"
#include "windows/Win32ProviderMemory.h"
#include "windows/Win32LibSystemProvider.h"
#include "windows/Win32PThreadPolicy.h"
#include "windows/Win32CoreFoundationRuntime.h"
#include "windows/Win32FoundationRuntime.h"
#include "windows/Win32CoreGraphicsProvider.h"
#include "windows/Win32CGLProvider.h"
#include "windows/Win32OpenGLProvider.h"
#include "windows/Win32TextInputSourcesProvider.h"
#include "windows/Win32ImageIOProvider.h"
#include "windows/Win32QuartzCoreProvider.h"
#include "windows/Win32CFNetworkProvider.h"
#include "windows/Win32CoreTextProvider.h"
#include "windows/Win32SecurityProvider.h"
#include "windows/Win32LibObjCProvider.h"
#include "windows/Win32UniformTypeIdentifiersProvider.h"
#include "windows/Win32IOKitProvider.h"
#include "windows/Win32AppleFrameworkSupportProvider.h"
#include "windows/Win32PackageKitProvider.h"
#endif

namespace mosaic::runtime {

namespace {

using detail::emitInitializationTrace;
using detail::appendImageMemoryRegions;

// Same MSVC debug-STL TLS caveat as tlsInitializingGuestClasses(): keep
// per-thread pools behind zero-initialized pointers instead of thread_local
// containers with dynamic constructors.
thread_local std::vector<std::unique_ptr<exec::AArch64GuestExecutor>>*
    gNestedGuestExecutorPoolPtr = nullptr;
thread_local std::vector<std::unique_ptr<exec::GuestStack>>*
    gNestedGuestStackPoolPtr = nullptr;
thread_local std::vector<size_t>* gNestedGuestStackSizesPtr = nullptr;

std::vector<std::unique_ptr<exec::AArch64GuestExecutor>>&
nestedGuestExecutorPool() {
    if (gNestedGuestExecutorPoolPtr == nullptr) {
        gNestedGuestExecutorPoolPtr =
            new std::vector<std::unique_ptr<exec::AArch64GuestExecutor>>();
    }
    return *gNestedGuestExecutorPoolPtr;
}

std::vector<std::unique_ptr<exec::GuestStack>>& nestedGuestStackPool() {
    if (gNestedGuestStackPoolPtr == nullptr) {
        gNestedGuestStackPoolPtr =
            new std::vector<std::unique_ptr<exec::GuestStack>>();
    }
    return *gNestedGuestStackPoolPtr;
}

std::vector<size_t>& nestedGuestStackSizes() {
    if (gNestedGuestStackSizesPtr == nullptr) {
        gNestedGuestStackSizesPtr = new std::vector<size_t>();
    }
    return *gNestedGuestStackSizesPtr;
}

#if defined(_WIN32)
constexpr size_t kRecentSelectorCapacity = 4096;
std::array<std::atomic<uint64_t>, kRecentSelectorCapacity>
    gRecentSelectors{};
std::atomic<uint64_t> gRecentSelectorCursor{0};
std::once_flag gRecentWatchdogOnce;

void recordRecentSelector(uint64_t selector) {
    static const bool enabled =
        std::getenv("MOSAIC_TRACE_RECENT") != nullptr;
    if (!enabled || selector == 0) return;
    const uint64_t index =
        gRecentSelectorCursor.fetch_add(1, std::memory_order_relaxed);
    gRecentSelectors[index & (kRecentSelectorCapacity - 1)].store(
        selector, std::memory_order_relaxed);
}

void dumpRecentSelectors() {
    const uint64_t cursor = gRecentSelectorCursor.load(std::memory_order_relaxed);
    std::fprintf(stderr, "[MosaicRecent] cursor=%llu\n",
                 static_cast<unsigned long long>(cursor));
    const uint64_t count = std::min<uint64_t>(cursor, 160);
    std::unordered_map<uint64_t, unsigned> counts;
    std::vector<uint64_t> sequence;
    sequence.reserve(static_cast<size_t>(count));
    for (uint64_t i = 0; i < count; ++i) {
        const uint64_t index = cursor - count + i;
        const uint64_t selector =
            gRecentSelectors[index & (kRecentSelectorCapacity - 1)].load(
                std::memory_order_relaxed);
        sequence.push_back(selector);
        if (selector != 0) ++counts[selector];
    }
    std::fprintf(stderr, "[MosaicRecent] sequence:");
    for (const uint64_t selector : sequence) {
        const auto name = objc::selectorName(selector);
        std::fprintf(stderr, " %.*s", static_cast<int>(name.size()), name.data());
    }
    std::fprintf(stderr, "\n[MosaicRecent] counts:");
    for (const auto& [selector, occurrences] : counts) {
        const auto name = objc::selectorName(selector);
        std::fprintf(stderr, " %.*s=%u", static_cast<int>(name.size()),
                     name.data(), occurrences);
    }
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
}

void startRecentSelectorWatchdog() {
    if (std::getenv("MOSAIC_TRACE_RECENT") == nullptr) return;
    std::call_once(gRecentWatchdogOnce, [] {
        std::thread([] {
            uint64_t lastCursor = 0;
            unsigned intervalMs = 15000;
            if (const char* configured =
                    std::getenv("MOSAIC_RECENT_INTERVAL_MS");
                configured != nullptr && configured[0] != '\0') {
                const unsigned parsed = static_cast<unsigned>(
                    std::strtoul(configured, nullptr, 10));
                if (parsed >= 50 && parsed <= 60000) intervalMs = parsed;
            }
            for (;;) {
                std::this_thread::sleep_for(
                    std::chrono::milliseconds(intervalMs));
                const uint64_t cursor =
                    gRecentSelectorCursor.load(std::memory_order_relaxed);
                if (cursor == lastCursor) {
                    if (intervalMs >= 1000) {
                        std::fprintf(stderr,
                                     "[MosaicRecent] idle cursor=%llu\n",
                                     static_cast<unsigned long long>(cursor));
                        if (std::getenv("MOSAIC_TRACE_SERVICES_RECENT") !=
                            nullptr) {
                            exec::dumpRecentHostCallServices();
                        }
                        std::fflush(stderr);
                    }
                    continue;
                }
                lastCursor = cursor;
                dumpRecentSelectors();
                if (std::getenv("MOSAIC_TRACE_SERVICES_RECENT") != nullptr) {
                    exec::dumpRecentHostCallServices();
                }
            }
        }).detach();
    });
}
#endif

#if !defined(_WIN32)
constexpr std::array<std::string_view, 9> kForwardedFrameworks{
    "Foundation", "CoreFoundation", "CoreGraphics", "QuartzCore", "Metal",
    "Security",   "Network",        "CFNetwork",     "AVFoundation",
};
constexpr std::array<std::string_view, 4> kCompatibilityFrameworks{
    "Cocoa", "IOKit", "OpenGL", "CoreServices",
};
#endif
constexpr uint32_t kSectionTypeMask = 0xff;
constexpr uint32_t kModuleInitializerPointers = 0x9;
constexpr uint32_t kModuleTerminatorPointers = 0xa;
constexpr uint32_t kInitializerOffsets = 0x16;

struct GuestProgramVariables {
    const void* machHeader = nullptr;
    int* argumentCount = nullptr;
    const char*** argumentValues = nullptr;
    const char*** environment = nullptr;
    const char** programName = nullptr;
};

struct GuestInitializerContext {
    int argumentCount = 0;
    const char* const* argumentValues = nullptr;
    const char* const* environment = nullptr;
    const char* const* apple = nullptr;
    const GuestProgramVariables* variables = nullptr;
};

bool readGuestU64(const exec::AArch64GuestServiceCallFrame& frame,
                  uint64_t address, uint64_t& out) {
#if defined(_WIN32)
    if (const auto* region = detail::findGuestRegion(
            frame, address, sizeof(out), exec::GuestMemoryAccess::Read);
        region != nullptr) {
        std::memcpy(&out,
                    region->hostBase + static_cast<size_t>(
                        address - region->guestBase),
                    sizeof(out));
        return true;
    }
    return false;
#else
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Read) ||
            address < region.guestBase) {
            continue;
        }
        const uint64_t offset = address - region.guestBase;
        if (offset > region.size || sizeof(out) > region.size - static_cast<size_t>(offset)) {
            continue;
        }
        std::memcpy(&out, region.hostBase + static_cast<size_t>(offset), sizeof(out));
        return true;
    }
    return false;
#endif
}

#if defined(_WIN32)
struct GuestClassInitializationState {
    std::mutex mutex;
    std::condition_variable condition;
    std::unordered_set<uint64_t> initialized;
    std::unordered_set<uint64_t> running;
};

GuestClassInitializationState& guestClassInitializationState() {
    static auto* state = new GuestClassInitializationState;
    return *state;
}

// MSVC debug-STL thread_local containers rely on dynamic TLS initialization;
// detached guest worker threads can enter guest callbacks before that proxy is
// constructed. A zero-initialized TLS pointer with a lazily allocated container
// avoids dereferencing a null debug container proxy.
thread_local std::unordered_set<uint64_t>* tlsInitializingGuestClassesPtr =
    nullptr;

std::unordered_set<uint64_t>& tlsInitializingGuestClasses() {
    if (tlsInitializingGuestClassesPtr == nullptr) {
        tlsInitializingGuestClassesPtr = new std::unordered_set<uint64_t>();
    }
    return *tlsInitializingGuestClassesPtr;
}

thread_local std::vector<exec::AArch64GuestMemoryRegion>*
    tlsActiveNestedGuestStacksPtr = nullptr;

std::vector<exec::AArch64GuestMemoryRegion>& activeNestedGuestStacksRef() {
    if (tlsActiveNestedGuestStacksPtr == nullptr) {
        tlsActiveNestedGuestStacksPtr =
            new std::vector<exec::AArch64GuestMemoryRegion>();
    }
    return *tlsActiveNestedGuestStacksPtr;
}

thread_local std::unordered_set<uint64_t>* tlsKnownInitializedGuestClassesPtr =
    nullptr;

std::unordered_set<uint64_t>& tlsKnownInitializedGuestClasses() {
    if (tlsKnownInitializedGuestClassesPtr == nullptr) {
        tlsKnownInitializedGuestClassesPtr = new std::unordered_set<uint64_t>();
    }
    return *tlsKnownInitializedGuestClassesPtr;
}

core::Status ensureGuestClassInitialized(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t receiver) {
    if (receiver == 0) return core::Status::ok();
    uint64_t classToken = 0;
    uint64_t canonical = 0;
    if (!objc::windowsResolveRuntimeClassForReceiver(
            receiver, classToken, canonical)) {
        uint64_t isa = 0;
        if (!readGuestU64(frame, receiver, isa) || isa == 0) {
            return core::Status::ok();
        }
        if (!objc::windowsResolveRuntimeClassForReceiver(
                isa, classToken, canonical)) {
            return core::Status::ok();
        }
    }
    if (classToken == 0 || canonical == 0) return core::Status::ok();
    static const uint64_t initializeSelector =
        objc::internSelector("initialize");
    if (tlsKnownInitializedGuestClasses().contains(canonical)) {
        return core::Status::ok();
    }
    {
        std::lock_guard lock(guestClassInitializationState().mutex);
        if (guestClassInitializationState().initialized.contains(canonical)) {
            tlsKnownInitializedGuestClasses().insert(canonical);
            return core::Status::ok();
        }
        if (tlsInitializingGuestClasses().contains(canonical)) {
            return core::Status::ok();
        }
    }

    std::vector<uint64_t> chain;
    uint64_t current = classToken;
    for (unsigned depth = 0; current != 0 && depth < 1024; ++depth) {
        const uint64_t currentCanonical =
            objc::windowsRuntimeClassIdentity(current);
        bool duplicate = false;
        for (const uint64_t existing : chain) {
            if (objc::windowsRuntimeClassIdentity(existing) == currentCanonical) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) break;
        chain.push_back(current);
        const auto superclass = objc::windowsSuperclassToken(current);
        if (!superclass.has_value() || *superclass == 0) break;
        current = objc::windowsGuestClassToken(*superclass);
    }
    std::reverse(chain.begin(), chain.end());

    for (const uint64_t clsToken : chain) {
        const uint64_t clsCanonical =
            objc::windowsRuntimeClassIdentity(clsToken);
        {
            std::unique_lock lock(guestClassInitializationState().mutex);
            if (guestClassInitializationState().initialized.contains(clsCanonical) ||
                tlsInitializingGuestClasses().contains(clsCanonical)) {
                continue;
            }
            guestClassInitializationState().condition.wait(lock, [&] {
                return !guestClassInitializationState().running.contains(
                    clsCanonical);
            });
            if (guestClassInitializationState().initialized.contains(clsCanonical)) {
                continue;
            }
            guestClassInitializationState().running.insert(clsCanonical);
        }
        tlsInitializingGuestClasses().insert(clsCanonical);
        core::Status result = core::Status::ok();
        const auto method =
            objc::resolveMethod(clsToken, initializeSelector, true);
        if (method.has_value() && method->implementation != 0) {
            uint64_t ignoredResult = 0;
            if (method->blockImplementation != 0) {
                std::array<uint64_t, 8> userArguments{};
                userArguments[0] = clsToken;
                result = detail::win32FoundationInvokeGuestBlock(
                    frame, method->blockImplementation, userArguments, 1,
                    ignoredResult);
            } else {
                std::array<uint64_t, 8> arguments{};
                arguments[0] = clsToken;
                result = detail::win32FoundationInvokeGuestFunction(
                    method->implementation, arguments, 1, ignoredResult);
            }
        }
        tlsInitializingGuestClasses().erase(clsCanonical);
        {
            std::lock_guard lock(guestClassInitializationState().mutex);
            guestClassInitializationState().running.erase(clsCanonical);
            if (result) {
                guestClassInitializationState().initialized.insert(clsCanonical);
                tlsKnownInitializedGuestClasses().insert(clsCanonical);
            }
        }
        guestClassInitializationState().condition.notify_all();
        if (!result) return result;
    }
    return core::Status::ok();
}

core::Status invokeGuestBlockMethod(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t block,
    uint64_t receiver, uint64_t& result) {
    std::array<uint64_t, 8> userArguments{};
    userArguments[0] = receiver;
    for (size_t index = 0; index < 6; ++index) {
        userArguments[1 + index] = frame.generalPurpose[2 + index];
    }
    return detail::win32FoundationInvokeGuestBlock(
        frame, block, userArguments, 7, result);
}
#endif

struct RetainedExecution {
    std::vector<std::shared_ptr<exec::ExecutableMemory>> memories;
    std::vector<std::shared_ptr<void>> runtimeObjects;
};

struct DynamicUnwindSections {
    uintptr_t dsoBase = 0;
    uintptr_t dwarfSection = 0;
    size_t dwarfSectionLength = 0;
    uintptr_t compactUnwindSection = 0;
    size_t compactUnwindSectionLength = 0;
};

struct GuestUnwindRecord {
    uint64_t imageStart = 0;
    uint64_t imageEnd = 0;
    DynamicUnwindSections sections;
};

std::mutex& guestUnwindMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

std::vector<GuestUnwindRecord>& guestUnwindRecords() {
    static auto* records = new std::vector<GuestUnwindRecord>;
    return *records;
}

extern "C" int findGuestUnwindSections(uintptr_t address,
                                        DynamicUnwindSections* sections) {
    if (sections == nullptr) {
        return 0;
    }
    std::lock_guard lock(guestUnwindMutex());
    for (const auto& record : guestUnwindRecords()) {
        if (address >= record.imageStart && address < record.imageEnd) {
            *sections = record.sections;
            return 1;
        }
    }
    return 0;
}

core::Status registerGuestUnwindInfo(const loader::MappedImage& image,
                                     bool& registered) {
    registered = false;
    GuestUnwindRecord record;
    record.imageStart = image.loadAddress();
    if (image.virtualSpanSize() > std::numeric_limits<uint64_t>::max() - record.imageStart) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "guest unwind image range overflows");
    }
    record.imageEnd = record.imageStart + image.virtualSpanSize();
    record.sections.dsoBase = record.imageStart;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__eh_frame" && section.name != "__unwind_info") {
                continue;
            }
            const auto address = image.runtimeAddressForVMAddress(section.virtualAddress);
            if (!address.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "guest unwind section is outside mapped memory");
            }
            if (section.name == "__eh_frame") {
                record.sections.dwarfSection = *address;
                record.sections.dwarfSectionLength = static_cast<size_t>(section.size);
            } else {
                record.sections.compactUnwindSection = *address;
                record.sections.compactUnwindSectionLength =
                    static_cast<size_t>(section.size);
            }
        }
    }
    if (record.sections.dwarfSectionLength == 0 &&
        record.sections.compactUnwindSectionLength == 0) {
        return core::Status::ok();
    }

    using Finder = int (*)(uintptr_t, DynamicUnwindSections*);
    using AddFinder = int (*)(Finder);
    static std::once_flag finderOnce;
    static int finderResult = std::numeric_limits<int>::min();
    std::call_once(finderOnce, [] {
        auto* symbol = dlsym(RTLD_DEFAULT, "__unw_add_find_dynamic_unwind_sections");
        if (symbol == nullptr) {
            return;
        }
        const auto addFinder = reinterpret_cast<AddFinder>(symbol);
        finderResult = addFinder(&findGuestUnwindSections);
    });
    if (finderResult == 0) {
        std::lock_guard lock(guestUnwindMutex());
        guestUnwindRecords().push_back(record);
        registered = true;
        return core::Status::ok();
    }

    if (record.sections.dwarfSectionLength != 0) {
        using AddEHFrameSection = void (*)(uintptr_t);
        auto* symbol = dlsym(RTLD_DEFAULT, "__unw_add_dynamic_eh_frame_section");
        if (symbol != nullptr) {
            const auto addEHFrameSection = reinterpret_cast<AddEHFrameSection>(symbol);
            addEHFrameSection(record.sections.dwarfSection);
            registered = true;
            return core::Status::ok();
        }
    }
#if defined(__APPLE__)
    return core::Status::error(
        core::StatusCode::Unsupported,
        "host libunwind cannot register the guest image's unwind metadata");
#else
    return core::Status::ok();
#endif
}

void retainExecution(std::vector<std::shared_ptr<exec::ExecutableMemory>> memories,
                     std::vector<std::shared_ptr<void>> runtimeObjects) {
    static auto* mutex = new std::mutex;
    static auto* executions = new std::vector<RetainedExecution>;
    std::lock_guard lock(*mutex);
    executions->push_back({std::move(memories), std::move(runtimeObjects)});
}


#if !defined(_WIN32)
std::string frameworkInstallName(std::string_view framework) {
    return "/System/Library/Frameworks/" + std::string(framework) + ".framework/" +
           std::string(framework);
}
#endif

void appendReadOnlyHostRegion(const void* address, size_t size,
                              std::vector<exec::AArch64GuestMemoryRegion>& regions) {
    if (address == nullptr || size == 0) return;
    const auto guestAddress = reinterpret_cast<uint64_t>(address);
    regions.push_back({guestAddress, reinterpret_cast<uint8_t*>(const_cast<void*>(address)),
                       size, exec::GuestMemoryAccess::Read});
}

void appendReadWriteHostRegion(
    void* address, size_t size,
    std::vector<exec::AArch64GuestMemoryRegion>& regions) {
    if (address == nullptr || size == 0) return;
    const auto guestAddress = reinterpret_cast<uint64_t>(address);
    regions.push_back({guestAddress, static_cast<uint8_t*>(address), size,
                       exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write});
}

void appendMutableCString(
    char* value, std::vector<exec::AArch64GuestMemoryRegion>& regions) {
    if (value == nullptr) return;
    appendReadWriteHostRegion(value, std::strlen(value) + 1U, regions);
}

core::Status invokeTranslatedGuest(
    exec::AArch64GuestExecutor& executor, uint64_t entryPoint,
    const std::array<uint64_t, 8>& arguments, size_t argumentCount,
    uint64_t stackPointer, const std::vector<exec::AArch64GuestMemoryRegion>& memory,
    uint64_t& returnValue, exec::AArch64GuestServiceDispatcher* dispatcher = nullptr,
    const std::array<exec::AArch64GuestVector, 8>* vectorArguments = nullptr,
    size_t vectorArgumentCount = 0) {
    exec::AArch64GuestCall call;
    call.entryPoint = entryPoint;
    call.stackPointer = stackPointer;
    call.arguments = arguments;
    call.argumentCount = argumentCount;
    call.serviceDispatcher = dispatcher;
    if (vectorArguments != nullptr) {
        call.vectorArguments = *vectorArguments;
        call.vectorArgumentCount = vectorArgumentCount;
    }
    exec::AArch64GuestCallResult result;
    auto status = executor.invoke(call, memory, result);
    if (!status) return status;
    returnValue = result.x0;
    return core::Status::ok();
}

core::Status runInitializers(
    const loader::MappedImage& image, std::string_view imageIdentity,
    const GuestInitializerContext& context,
    exec::AArch64GuestExecutor* translatedExecutor,
    const std::vector<exec::AArch64GuestMemoryRegion>* translatedMemory,
    uint64_t translatedStackPointer, exec::AArch64GuestServiceDispatcher* translatedDispatcher,
    size_t& initializerCount) {
    initializerCount = 0;
    bool traceEntered = false;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            const uint32_t sectionType = section.flags & kSectionTypeMask;
            if (sectionType != kModuleInitializerPointers &&
                sectionType != kInitializerOffsets) {
                continue;
            }
            const uint64_t entrySize =
                sectionType == kModuleInitializerPointers ? sizeof(uint64_t) : sizeof(uint32_t);
            if (section.size % entrySize != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "initializer section has a partial entry");
            }
            const auto runtimeAddress =
                image.runtimeAddressForVMAddress(section.virtualAddress);
            if (!runtimeAddress.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "initializer section is outside guest memory");
            }
            const auto* entries = reinterpret_cast<const uint8_t*>(*runtimeAddress);
            for (uint64_t index = 0; index < section.size / entrySize; ++index) {
                uint64_t initializerAddress = 0;
                if (sectionType == kModuleInitializerPointers) {
                    std::memcpy(&initializerAddress, entries + index * entrySize,
                                sizeof(initializerAddress));
                } else {
                    uint32_t initializerOffset = 0;
                    std::memcpy(&initializerOffset, entries + index * entrySize,
                                sizeof(initializerOffset));
                    if (initializerOffset >
                        std::numeric_limits<uint64_t>::max() - image.loadAddress()) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "initializer offset overflows");
                    }
                    initializerAddress = image.loadAddress() + initializerOffset;
                }
                if (initializerAddress == 0) {
                    continue;
                }
                if (traceEntered && detail::initializationTraceEnabled()) {
                    std::fprintf(stderr,
                        "[MosaicInit] event=initializer-call path=%s offset=0x%llx\n",
                        std::string(imageIdentity).c_str(),
                        static_cast<unsigned long long>(
                            initializerAddress - image.loadAddress()));
                }
                if (!traceEntered) {
                    emitInitializationTrace("initializer-enter", imageIdentity);
                    traceEntered = true;
                }
                if (translatedExecutor != nullptr) {
                    if (translatedMemory == nullptr) {
                        return core::Status::error(core::StatusCode::InternalError,
                                                   "translated initializer has no guest memory map");
                    }
                    std::array<uint64_t, 8> args{};
                    args[0] = static_cast<uint64_t>(context.argumentCount);
                    args[1] = reinterpret_cast<uint64_t>(context.argumentValues);
                    args[2] = reinterpret_cast<uint64_t>(context.environment);
                    args[3] = reinterpret_cast<uint64_t>(context.apple);
                    args[4] = reinterpret_cast<uint64_t>(context.variables);
                    uint64_t ignoredReturn = 0;
                    auto callStatus = invokeTranslatedGuest(
                        *translatedExecutor, initializerAddress, args, 5,
                        translatedStackPointer, *translatedMemory, ignoredReturn,
                        translatedDispatcher);
                    if (!callStatus) return callStatus;
                } else {
                    using InitializerFunction = void (*)(
                        int, const char* const*, const char* const*,
                        const char* const*, const GuestProgramVariables*);
                    reinterpret_cast<InitializerFunction>(initializerAddress)(
                        context.argumentCount, context.argumentValues,
                        context.environment, context.apple, context.variables);
                }
                ++initializerCount;
            }
        }
    }
    if (traceEntered) {
        emitInitializationTrace("initializer-complete", imageIdentity, {}, {}, initializerCount);
    }
    return core::Status::ok();
}

struct TranslatedTerminator {
    uint64_t function = 0;
    uint64_t argument = 0;
    uint64_t dso = 0;
};

core::Status registerTerminators(
    const loader::MappedImage& image,
    std::vector<TranslatedTerminator>* translatedTerminators, size_t& terminatorCount) {
    terminatorCount = 0;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if ((section.flags & kSectionTypeMask) != kModuleTerminatorPointers) {
                continue;
            }
            if (image.info().architecture == loader::Architecture::Arm64e) {
                continue;
            }
            if (section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "terminator section has a partial entry");
            }
            const auto runtimeAddress =
                image.runtimeAddressForVMAddress(section.virtualAddress);
            if (!runtimeAddress.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "terminator section is outside guest memory");
            }
            const auto* entries = reinterpret_cast<const uint8_t*>(*runtimeAddress);
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                uint64_t terminatorAddress = 0;
                std::memcpy(&terminatorAddress, entries + index * sizeof(uint64_t),
                            sizeof(terminatorAddress));
                const auto executableSegment =
                    std::find_if(image.info().segments.begin(), image.info().segments.end(),
                                 [&image, terminatorAddress](const auto& candidate) {
                                     const auto start = image.runtimeAddressForVMAddress(
                                         candidate.virtualAddress);
                                     return start.has_value() &&
                                            (candidate.initialProtection & 0x4) != 0 &&
                                            terminatorAddress >= *start &&
                                            terminatorAddress - *start < candidate.virtualSize;
                                 });
                if (terminatorAddress == 0 ||
                    executableSegment == image.info().segments.end()) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "terminator does not point to guest code");
                }
                if (translatedTerminators != nullptr) {
                    translatedTerminators->push_back({terminatorAddress, 0, 0});
                    ++terminatorCount;
                    continue;
                }
                using Terminator = void (*)(void*);
                using CxaAtExit = int (*)(Terminator, void*, void*);
                static const auto cxaAtExit = reinterpret_cast<CxaAtExit>(
                    dlsym(RTLD_DEFAULT, "__cxa_atexit"));
                if (cxaAtExit == nullptr ||
                    cxaAtExit(reinterpret_cast<Terminator>(terminatorAddress), nullptr,
                              reinterpret_cast<void*>(image.loadAddress())) != 0) {
                    return core::Status::error(
                        core::StatusCode::InternalError,
                        "could not register a guest Mach-O terminator");
                }
                ++terminatorCount;
            }
        }
    }
    return core::Status::ok();
}

}  // namespace

bool LaunchPlan::isReady() const {
    const auto hasUnresolved = [](const auto& dependency) {
        return dependency.disposition == DependencyDisposition::Unresolved;
    };
    return mainImage.type == loader::ImageType::Executable &&
           mainImage.entryPointOffset.has_value() && codeSignatureAccepted &&
           mappedImageSize != 0 && entryPointAddress.has_value() &&
           std::none_of(dependencies.begin(), dependencies.end(), hasUnresolved) &&
           std::all_of(guestImages.begin(), guestImages.end(), [&](const auto& guest) {
               return guest.image.type == loader::ImageType::DynamicLibrary &&
                      guest.codeSignatureAccepted && guest.mappedImageSize != 0 &&
                      std::none_of(guest.dependencies.begin(), guest.dependencies.end(),
                                   hasUnresolved);
           });
}

bool PreparedApplication::isReadyForExecution() const {
    return plan.isReady() && fixups.present && fixups.applied &&
           std::all_of(guestImages.begin(), guestImages.end(), [](const auto& guest) {
               return guest.fixups.present && guest.fixups.applied;
           });
}

ApplicationRuntime::ApplicationRuntime()
#if MOSAIC_ENABLE_ARM64_DBT && (defined(_M_X64) || defined(__x86_64__))
    : ApplicationRuntime(std::make_shared<exec::DynarmicExecutionProvider>()) {}
#else
    : ApplicationRuntime(std::make_shared<exec::NativeJITProvider>()) {}
#endif

ApplicationRuntime::ApplicationRuntime(
    std::shared_ptr<exec::ExecutionProvider> executionProvider)
    : ApplicationRuntime(std::move(executionProvider),
                         loader::makeHostProtectedImageMaterializer()) {}

ApplicationRuntime::ApplicationRuntime(
    std::shared_ptr<exec::ExecutionProvider> executionProvider,
    std::shared_ptr<const loader::ProtectedImageMaterializer> protectedImageMaterializer)
    : executionProvider_(std::move(executionProvider)),
      protectedImageMaterializer_(std::move(protectedImageMaterializer)) {
#if defined(_WIN32)
    // DVTSystemPrerequisitesUI is macOS's component-installer UI, a private
    // SwiftUI application layer. Windows has neither the component database
    // nor SwiftUI, so replace the image with a typed facade instead of
    // loading hundreds of SwiftUI imports that cannot execute here.
    router_.addRoute(
        "@rpath/DVTSystemPrerequisitesUI.framework/Versions/A/DVTSystemPrerequisitesUI",
        {"@mosaic/DVTSystemPrerequisitesUI", false});
    shimRegistry_ = compatibility::ShimRegistry::makeDefault();
#else
    router_.addRoute("/usr/lib/libSystem.B.dylib", {"/usr/lib/libSystem.B.dylib", true});
    router_.addRoute("/usr/lib/libc++.1.dylib", {"/usr/lib/libc++.1.dylib", true});
    router_.addRoute("/usr/lib/libobjc.A.dylib", {"/usr/lib/libobjc.A.dylib", true});
    router_.addRoute("/System/Library/Frameworks/AppKit.framework/AppKit",
                     {"@mosaic/AppKit", false});
    router_.addRoute("/System/Library/Frameworks/AppKit.framework/Versions/C/AppKit",
                     {"@mosaic/AppKit", false});
    for (const auto framework : kCompatibilityFrameworks) {
        router_.addRoute(frameworkInstallName(framework),
                         {"@mosaic/" + std::string(framework), false});
    }
    for (const auto framework : kForwardedFrameworks) {
        const auto installName = frameworkInstallName(framework);
        router_.addRoute(installName, {installName, true});
    }
#endif

    objc::initializeRuntimeBridge();
#if defined(_WIN32)
    const auto appKitBootstrapStatus = appKit_.initializeRuntime();
    if (!appKitBootstrapStatus) {
        core::logMessage(core::LogLevel::Warning, "appkit",
                         "Win32 AppKit bootstrap failed: " + appKitBootstrapStatus.message);
    } else {
        const uint64_t applicationSlot = appKit_.applicationDataSlot();
        if (applicationSlot != 0) {
            registerCompatibilityDataSymbol(
                "_NSApp", applicationSlot, sizeof(uint64_t),
                exec::GuestMemoryAccess::Read);
        }
        static uint64_t aqua = detail::win32FoundationStringConstant("NSAppearanceNameAqua");
        static uint64_t darkAqua = detail::win32FoundationStringConstant("NSAppearanceNameDarkAqua");
        registerCompatibilityDataSymbol(
            "_NSAppearanceNameAqua", reinterpret_cast<uint64_t>(&aqua), sizeof(aqua),
            exec::GuestMemoryAccess::Read);
        registerCompatibilityDataSymbol(
            "_NSAppearanceNameDarkAqua", reinterpret_cast<uint64_t>(&darkAqua), sizeof(darkAqua),
            exec::GuestMemoryAccess::Read);

        struct NSPoint64 { double x; double y; };
        struct NSSize64 { double width; double height; };
        static const NSPoint64 zeroPoint{0.0, 0.0};
        static const NSSize64 zeroSize{0.0, 0.0};
        registerCompatibilityDataSymbol(
            "_NSZeroPoint", reinterpret_cast<uint64_t>(&zeroPoint), sizeof(zeroPoint),
            exec::GuestMemoryAccess::Read);
        registerCompatibilityDataSymbol(
            "_NSZeroSize", reinterpret_cast<uint64_t>(&zeroSize), sizeof(zeroSize),
            exec::GuestMemoryAccess::Read);

        static uint64_t documentType = detail::win32FoundationStringConstant("DocumentType");
        static uint64_t fontSetChanged = detail::win32FoundationStringConstant("NSFontSetChangedNotification");
        static uint64_t foregroundColorAttribute = detail::win32FoundationStringConstant("NSColor");
        static uint64_t fontAttribute = detail::win32FoundationStringConstant("NSFont");
        static uint64_t htmlDocumentType = detail::win32FoundationStringConstant("NSHTML");
        static uint64_t rtfDocumentType = detail::win32FoundationStringConstant("NSRTF");
        registerCompatibilityDataSymbol("_NSDocumentTypeDocumentAttribute",
            reinterpret_cast<uint64_t>(&documentType), sizeof(documentType), exec::GuestMemoryAccess::Read);
        registerCompatibilityDataSymbol("_NSFontSetChangedNotification",
            reinterpret_cast<uint64_t>(&fontSetChanged), sizeof(fontSetChanged), exec::GuestMemoryAccess::Read);
        registerCompatibilityDataSymbol("_NSForegroundColorAttributeName",
            reinterpret_cast<uint64_t>(&foregroundColorAttribute), sizeof(foregroundColorAttribute),
            exec::GuestMemoryAccess::Read);
        registerCompatibilityDataSymbol("_NSFontAttributeName",
            reinterpret_cast<uint64_t>(&fontAttribute), sizeof(fontAttribute),
            exec::GuestMemoryAccess::Read);
        registerCompatibilityDataSymbol("_NSHTMLTextDocumentType",
            reinterpret_cast<uint64_t>(&htmlDocumentType), sizeof(htmlDocumentType), exec::GuestMemoryAccess::Read);
        registerCompatibilityDataSymbol("_NSRTFTextDocumentType",
            reinterpret_cast<uint64_t>(&rtfDocumentType), sizeof(rtfDocumentType), exec::GuestMemoryAccess::Read);

        static uint64_t cocoaErrorDomain =
            detail::win32FoundationStringConstant("NSCocoaErrorDomain");
        static uint64_t filePathErrorKey =
            detail::win32FoundationStringConstant("NSFilePathErrorKey");
        static uint64_t localizedDescriptionKey =
            detail::win32FoundationStringConstant("NSLocalizedDescriptionKey");
        static uint64_t localizedFailureReasonErrorKey =
            detail::win32FoundationStringConstant("NSLocalizedFailureReasonErrorKey");
        static uint64_t localizedRecoveryOptionsErrorKey =
            detail::win32FoundationStringConstant("NSLocalizedRecoveryOptionsErrorKey");
        static uint64_t localizedRecoverySuggestionErrorKey =
            detail::win32FoundationStringConstant("NSLocalizedRecoverySuggestionErrorKey");
        static uint64_t recoveryAttempterErrorKey =
            detail::win32FoundationStringConstant("NSRecoveryAttempterErrorKey");
        static uint64_t underlyingErrorKey =
            detail::win32FoundationStringConstant("NSUnderlyingErrorKey");
        static uint64_t fileImmutable =
            detail::win32FoundationStringConstant("NSFileImmutable");
        for (const auto& [name, slot] : std::initializer_list<std::pair<const char*, uint64_t*>>{
                 {"_NSCocoaErrorDomain", &cocoaErrorDomain},
                 {"_NSFilePathErrorKey", &filePathErrorKey},
                 {"_NSLocalizedDescriptionKey", &localizedDescriptionKey},
                 {"_NSLocalizedFailureReasonErrorKey", &localizedFailureReasonErrorKey},
                 {"_NSLocalizedRecoveryOptionsErrorKey", &localizedRecoveryOptionsErrorKey},
                 {"_NSLocalizedRecoverySuggestionErrorKey", &localizedRecoverySuggestionErrorKey},
                 {"_NSRecoveryAttempterErrorKey", &recoveryAttempterErrorKey},
                 {"_NSUnderlyingErrorKey", &underlyingErrorKey},
                 {"_NSFileImmutable", &fileImmutable}}) {
            registerCompatibilityDataSymbol(name, reinterpret_cast<uint64_t>(slot),
                                            sizeof(*slot), exec::GuestMemoryAccess::Read);
        }

        static uint64_t imageNameApplicationIcon =
            detail::win32FoundationStringConstant("NSApplicationIcon");
        registerCompatibilityDataSymbol("_NSImageNameApplicationIcon",
            reinterpret_cast<uint64_t>(&imageNameApplicationIcon),
            sizeof(imageNameApplicationIcon), exec::GuestMemoryAccess::Read);

        // NSModalPanelRunLoopMode is declared by AppKit but its documented value
        // is kCFRunLoopModalPanelMode; DVTSystemPrerequisitesUI imports it from
        // AppKit, so the AppKit install-name route must export it too.
        static uint64_t modalPanelRunLoopMode =
            detail::win32FoundationStringConstant("kCFRunLoopModalPanelMode");
        registerCompatibilityDataSymbol("_NSModalPanelRunLoopMode",
            reinterpret_cast<uint64_t>(&modalPanelRunLoopMode),
            sizeof(modalPanelRunLoopMode), exec::GuestMemoryAccess::Read);

        static double ultraLight = -0.80000001192092896;
        static double thin = -0.60000002384185791;
        static double light = -0.40000000596046448;
        static double regular = 0.0;
        static double medium = 0.23000000417232513;
        static double semibold = 0.30000001192092896;
        static double bold = 0.40000000596046448;
        static double heavy = 0.56000000238418579;
        static double black = 0.62000000476837158;
        for (const auto& [name, value] : std::initializer_list<std::pair<const char*, double*>>{
                 {"_NSFontWeightUltraLight", &ultraLight}, {"_NSFontWeightThin", &thin},
                 {"_NSFontWeightLight", &light}, {"_NSFontWeightRegular", &regular},
                 {"_NSFontWeightMedium", &medium}, {"_NSFontWeightSemibold", &semibold},
                 {"_NSFontWeightBold", &bold}, {"_NSFontWeightHeavy", &heavy},
                 {"_NSFontWeightBlack", &black}}) {
            registerCompatibilityDataSymbol(name, reinterpret_cast<uint64_t>(value), sizeof(*value),
                                            exec::GuestMemoryAccess::Read);
        }

        const auto rectFillABI =
            exec::darwinBridgeABIForSymbol("_NSRectFillUsingOperation");
        const exec::AArch64TypedHostCallHandler rectFillHandler = [](auto&) {
            // AppKit permits startup/layout drawing probes when no graphics
            // context is current. The iPadOS shim follows the same rule.
            // Win32 has no CoreGraphics-backed NSGraphicsContext yet, so there
            // is intentionally nothing to paint here.
            return core::Status::ok();
        };
        registerCompatibilityHostCall(
            "NSRectFillUsingOperation", rectFillABI, rectFillHandler);
        registerCompatibilityHostCall(
            "_NSRectFillUsingOperation", rectFillABI, rectFillHandler);
    }
    void* foundationStringClass = nullptr;
    (void)objc::ensureWindowsHostClass(
        "NSString", "NSObject", foundationStringClass);
    void* constantStringClass = nullptr;
    const auto constantStringStatus = objc::ensureWindowsHostClass(
        "NSConstantString", "NSString", constantStringClass);
    if (constantStringStatus && constantStringClass != nullptr) {
        registerCompatibilityDataSymbol(
            "___CFConstantStringClassReference",
            reinterpret_cast<uint64_t>(constantStringClass), sizeof(uint64_t),
            exec::GuestMemoryAccess::Read);
    }
#endif
    const auto applicationMainABI =
        exec::darwinBridgeABIForSymbol("_NSApplicationMain");
    const exec::AArch64TypedHostCallHandler applicationMainHandler =
        [this](auto& frame) {
            int exitCode = 0;
            const auto status = appKit_.runApplicationMain(
                static_cast<int>(frame.generalPurpose[0]),
                frame.generalPurpose[1], exitCode);
            frame.generalPurpose[0] = static_cast<uint64_t>(
                static_cast<int64_t>(exitCode));
            return status;
        };
    compatibilityHostCalls_["NSApplicationMain"] =
        CompatibilityHostCall{applicationMainABI, applicationMainHandler, 0, false, false};
    compatibilityHostCalls_["_NSApplicationMain"] =
        CompatibilityHostCall{applicationMainABI, applicationMainHandler, 0, false, false};

    const auto objcMessageABI = exec::darwinBridgeABIForSymbol("_objc_msgSend");
    const exec::AArch64TypedHostCallHandler objcMessageHandler = [this](auto& frame) {
        const uint64_t receiver = frame.generalPurpose[0];
        const uint64_t selector = frame.generalPurpose[1];
#if defined(_WIN32)
        recordRecentSelector(selector);
        auto initializationStatus = ensureGuestClassInitialized(frame, receiver);
        if (!initializationStatus) {
            frame.scratch16 = frame.linkRegister;
            return initializationStatus;
        }
        uint64_t effectiveSelector = selector;
        if (const auto hostMethod =
                objc::resolveWindowsHostMethod(receiver, selector);
            hostMethod.has_value()) {
            if (hostMethod->hostDispatch) {
                if (hostMethod->dispatchSelector != 0) {
                    effectiveSelector = hostMethod->dispatchSelector;
                }
            } else if (!hostMethod->hostStub) {
                if (hostMethod->blockImplementation != 0) {
                    uint64_t blockResult = 0;
                    const auto blockStatus = invokeGuestBlockMethod(
                        frame, hostMethod->blockImplementation, receiver,
                        blockResult);
                    if (!blockStatus) return blockStatus;
                    frame.generalPurpose[0] = blockResult;
                    frame.scratch16 = frame.linkRegister;
                } else {
                    frame.scratch16 = hostMethod->implementation;
                }
                return core::Status::ok();
            }
        }
        if (effectiveSelector != selector) {
            frame.generalPurpose[1] = effectiveSelector;
        }
        bool utiHandled = false;
        auto utiStatus =
            detail::dispatchWin32UniformTypeIdentifiersMessage(frame, utiHandled);
        if (!utiStatus || utiHandled) {
            frame.scratch16 = frame.linkRegister;
            return utiStatus;
        }
        bool packageKitHandled = false;
        auto packageKitStatus =
            detail::dispatchWin32PackageKitMessage(frame, packageKitHandled);
        if (!packageKitStatus || packageKitHandled) {
            frame.scratch16 = frame.linkRegister;
            return packageKitStatus;
        }
        bool foundationHandled = false;
        auto foundationStatus = detail::dispatchWin32FoundationMessage(frame, foundationHandled);
        if (!foundationStatus || foundationHandled) {
            frame.scratch16 = frame.linkRegister;
            return foundationStatus;
        }
#endif
        bool compatibilityHandled = false;
        auto compatibilityStatus =
            appKit_.dispatchCompatibilityMessage(frame, compatibilityHandled);
        if (!compatibilityStatus || compatibilityHandled) {
            frame.scratch16 = frame.linkRegister;
            return compatibilityStatus;
        }
#if defined(_WIN32)
        if (std::getenv("MOSAIC_TRACE_ASSERT") != nullptr) {
            const auto tracedSelector = objc::selectorName(selector);
            if (tracedSelector ==
                "_handleAssertionWithDescription:signature:extraBacktrace:handler:exception:exceptionDescription:") {
                std::fprintf(stderr, "[MosaicAssert] recv=0x%llx args=",
                             static_cast<unsigned long long>(receiver));
                for (unsigned index = 2; index < 8; ++index) {
                    std::fprintf(stderr, "%s0x%llx", index == 2 ? "" : ",",
                                 static_cast<unsigned long long>(
                                     frame.generalPurpose[index]));
                }
                std::fprintf(stderr, "\n");
                for (unsigned index : {2U, 3U, 7U}) {
                    std::string text;
                    if (detail::win32FoundationStringValue(
                            frame, frame.generalPurpose[index], text)) {
                        std::fprintf(stderr, "[MosaicAssert] arg%u=%s\n", index,
                                     text.c_str());
                    }
                }
                std::fflush(stderr);
            }
        }
#endif
        if (receiver == 0) {
            // Darwin's objc_msgSend nil-receiver path zeroes x0/x1 and the
            // floating-point return registers so small struct returns such as
            // NSRange observe {0, 0} instead of stale argument registers.
            frame.generalPurpose[0] = 0;
            frame.generalPurpose[1] = 0;
            for (auto& vector : frame.vectors) vector = {};
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        const auto selectorText = objc::selectorName(effectiveSelector);
#if defined(_WIN32)
        const uint64_t argument0 = frame.generalPurpose[2];
        if (selectorText == "conformsToProtocol:") {
            uint64_t classToken = 0;
            std::string ignoredName;
            if (objc::windowsRuntimeClassName(receiver, ignoredName)) {
                classToken = receiver;
            } else if (uint64_t hostClass = 0;
                       objc::windowsHostObjectClass(receiver, hostClass)) {
                classToken = hostClass;
            } else {
                uint64_t isa = 0;
                if (readGuestU64(frame, receiver, isa)) classToken = isa;
            }
            frame.generalPurpose[0] =
                objc::windowsRuntimeClassConformsToProtocol(classToken,
                                                            argument0)
                    ? 1U : 0U;
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        const auto isClassToken = [](uint64_t token) {
            if (token == 0) return false;
            if (objc::isWindowsHostClass(reinterpret_cast<void*>(token))) {
                return true;
            }
            std::string ignored;
            return objc::windowsRuntimeClassName(token, ignored);
        };
        const auto classTokenForObject = [&frame, &isClassToken](
                                             uint64_t object,
                                             uint64_t& classToken) {
            classToken = 0;
            if (object == 0) return false;
            if (isClassToken(object)) {
                classToken = objc::windowsRuntimeClassIdentity(object);
                return true;
            }
            if (objc::windowsObjectClassToken(object, classToken)) {
                classToken = objc::windowsRuntimeClassIdentity(classToken);
                return true;
            }
            uint64_t isa = 0;
            if (readGuestU64(frame, object, isa)) {
                classToken = objc::windowsRuntimeClassIdentity(isa);
                return true;
            }
            return false;
        };
        const auto isSubclassOrKind = [](uint64_t candidateClass,
                                         uint64_t targetClass) {
            candidateClass = objc::windowsRuntimeClassIdentity(candidateClass);
            targetClass = objc::windowsRuntimeClassIdentity(targetClass);
            if (candidateClass == 0 || targetClass == 0) return false;
            uint64_t current = candidateClass;
            for (unsigned depth = 0; current != 0 && depth < 1024; ++depth) {
                if (objc::windowsRuntimeClassIdentity(current) == targetClass) {
                    return true;
                }
                const auto superclass = objc::windowsSuperclassToken(current);
                if (!superclass.has_value()) return false;
                current = objc::windowsRuntimeClassIdentity(*superclass);
            }
            return false;
        };
        if (selectorText == "isSubclassOfClass:") {
            frame.generalPurpose[0] =
                isSubclassOrKind(receiver, argument0) ? 1U : 0U;
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        if (selectorText == "isKindOfClass:" ||
            selectorText == "isMemberOfClass:") {
            uint64_t receiverClass = 0;
            bool result = false;
            if (classTokenForObject(receiver, receiverClass)) {
                const uint64_t receiverCanonical =
                    objc::windowsRuntimeClassIdentity(receiverClass);
                const uint64_t argumentCanonical =
                    objc::windowsRuntimeClassIdentity(argument0);
                result = selectorText == "isMemberOfClass:"
                    ? receiverCanonical == argumentCanonical
                    : (receiverCanonical == argumentCanonical ||
                       isSubclassOrKind(receiverClass, argument0));
            }
            frame.generalPurpose[0] = result ? 1U : 0U;
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        if (selectorText == "class") {
            uint64_t receiverClass = 0;
            if (isClassToken(receiver)) {
                frame.generalPurpose[0] = objc::windowsGuestClassToken(
                    objc::windowsRuntimeClassIdentity(receiver));
            } else if (classTokenForObject(receiver, receiverClass)) {
                frame.generalPurpose[0] =
                    objc::windowsGuestClassToken(receiverClass);
            } else {
                frame.generalPurpose[0] = 0;
            }
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        if (selectorText == "superclass") {
            if (isClassToken(receiver)) {
                frame.generalPurpose[0] = objc::windowsRuntimeClassIdentity(
                    objc::windowsSuperclassToken(
                        objc::windowsRuntimeClassIdentity(receiver)).value_or(0));
            } else {
                uint64_t receiverClass = 0;
                if (classTokenForObject(receiver, receiverClass)) {
                    frame.generalPurpose[0] = objc::windowsRuntimeClassIdentity(
                        objc::windowsSuperclassToken(receiverClass).value_or(0));
                } else {
                    frame.generalPurpose[0] = 0;
                }
            }
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        if (selectorText == "respondsToSelector:") {
            bool responds = false;
            if (isClassToken(receiver)) {
                responds = objc::windowsObjectRespondsToSelector(receiver,
                                                                 argument0);
            } else {
                uint64_t hostClass = 0;
                if (objc::windowsHostObjectClass(receiver, hostClass)) {
                    responds = objc::windowsObjectRespondsToSelector(
                        receiver, argument0);
                } else {
                    uint64_t isa = 0;
                    if (readGuestU64(frame, receiver, isa)) {
                        responds = objc::windowsClassInstancesRespondToSelector(
                            isa, argument0);
                    }
                }
            }
            frame.generalPurpose[0] = responds ? 1U : 0U;
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        if (selectorText == "copy" || selectorText == "copyWithZone:" ||
            selectorText == "retain" || selectorText == "release" ||
            selectorText == "autorelease" || selectorText == "dealloc") {
            uint64_t isa = 0;
            bool guestReadable = readGuestU64(frame, receiver, isa);
            if (!guestReadable && exec::isHostReadableRange(receiver, 8)) {
                std::memcpy(&isa, reinterpret_cast<const void*>(receiver), 8);
            }
            std::string className;
            if (isa != 0 && objc::windowsRuntimeClassName(isa, className) &&
                className.find("Block") != std::string::npos) {
                if (selectorText == "copy" || selectorText == "copyWithZone:" ||
                    selectorText == "retain") {
                    uint64_t result = 0;
                    const auto state =
                        detail::win32LibSystemActiveProviderState();
                    if (guestReadable && state) {
                        const auto status =
                            detail::win32LibSystemCopyGuestBlock(
                                state, frame, receiver, result);
                        if (!status) return status;
                    } else {
                        result = reinterpret_cast<uint64_t>(
                            objc::copyWindowsBlock(
                                reinterpret_cast<const void*>(receiver)));
                    }
                    frame.generalPurpose[0] = result;
                    frame.scratch16 = frame.linkRegister;
                    return core::Status::ok();
                }
                if (selectorText == "release") {
                    const auto state =
                        detail::win32LibSystemActiveProviderState();
                    if (guestReadable && state) {
                        const auto status =
                            detail::win32LibSystemReleaseGuestBlock(
                                state, frame, receiver);
                        if (!status) return status;
                    } else {
                        objc::releaseWindowsBlock(
                            reinterpret_cast<const void*>(receiver));
                    }
                    frame.generalPurpose[0] = 0;
                    frame.scratch16 = frame.linkRegister;
                    return core::Status::ok();
                }
                if (selectorText == "autorelease" ||
                    selectorText == "dealloc") {
                    frame.generalPurpose[0] = receiver;
                    frame.scratch16 = frame.linkRegister;
                    return core::Status::ok();
                }
            }
        }
        const bool hostClassReceiver =
            objc::isWindowsHostClass(reinterpret_cast<void*>(receiver));
        uint64_t hostObjectClass = 0;
        const bool hostObjectReceiver =
            !hostClassReceiver &&
            objc::windowsHostObjectClass(receiver, hostObjectClass);
        if (hostClassReceiver || hostObjectReceiver) {
            if (selectorText == "respondsToSelector:") {
                frame.generalPurpose[0] =
                    objc::windowsObjectRespondsToSelector(receiver, argument0) ? 1U : 0U;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "instancesRespondToSelector:" && hostClassReceiver) {
                frame.generalPurpose[0] =
                    objc::windowsClassInstancesRespondToSelector(receiver, argument0) ? 1U : 0U;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "conformsToProtocol:") {
                const uint64_t cls = hostClassReceiver ? receiver : hostObjectClass;
                frame.generalPurpose[0] =
                    objc::windowsRuntimeClassConformsToProtocol(cls, argument0) ? 1U : 0U;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "isKindOfClass:" && hostObjectReceiver) {
                const bool kindMatch =
                    objc::windowsHostObjectIsKindOfClass(receiver, argument0);
                frame.generalPurpose[0] = kindMatch ? 1U : 0U;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "self" ||
                (selectorText == "retain" && hostClassReceiver) ||
                (selectorText == "autorelease" && hostClassReceiver) ||
                (selectorText == "release" && hostClassReceiver)) {
                frame.generalPurpose[0] = receiver;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (hostObjectReceiver && selectorText == "init") {
                // NSObject's default -init returns self; guest shadow classes
                // without their own -init reach this before any guest method
                // dispatch is available for the inherited NSObject method.
                frame.generalPurpose[0] = receiver;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "class") {
                frame.generalPurpose[0] =
                    hostClassReceiver ? receiver : hostObjectClass;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "superclass" && hostClassReceiver) {
                uint64_t result = 0;
                frame.generalPurpose[0] =
                    objc::windowsHostClassSuperclass(receiver, result) ? result : 0;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (hostClassReceiver &&
                (selectorText == "alloc" || selectorText == "allocWithZone:")) {
                uint64_t object = 0;
                const bool foundationAllocated =
                    detail::allocateWin32FoundationObject(receiver, object);
                if (!foundationAllocated && object == 0 &&
                    !appKit_.allocateCompatibilityObject(receiver, object)) {
                    object = reinterpret_cast<uint64_t>(
                        objc::createWindowsGuestObject(receiver));
                }
                if (object == 0) {
                    object = reinterpret_cast<uint64_t>(
                        objc::createWindowsHostObject(reinterpret_cast<void*>(receiver)));
                }
                if (object == 0) {
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        "objc_msgSend alloc class is not allocatable on Win32");
                }
                frame.generalPurpose[0] = object;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
        }
        if (!hostClassReceiver && !hostObjectReceiver &&
            (selectorText == "alloc" || selectorText == "allocWithZone:") &&
            objc::windowsObjectIsClass(receiver)) {
            uint64_t object = 0;
            uint64_t guestClassToken = 0;
            uint64_t canonicalClass = 0;
            if (objc::windowsResolveRuntimeClassForReceiver(
                    receiver, guestClassToken, canonicalClass)) {
                const bool foundationAllocated = detail::allocateWin32FoundationObject(
                    guestClassToken, object);
                if (!foundationAllocated && object == 0 &&
                    !appKit_.allocateCompatibilityObject(guestClassToken,
                                                         object)) {
                    object = reinterpret_cast<uint64_t>(
                        objc::createWindowsGuestObject(guestClassToken));
                }
            }
            if (object == 0) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "objc_msgSend guest class alloc is not allocatable on Win32");
            }
            frame.generalPurpose[0] = object;
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        if (const auto hostMethod = objc::resolveWindowsHostMethod(receiver, selector);
            hostMethod.has_value() &&
            (!hostMethod->hostDispatch || hostMethod->hostStub)) {
            if (hostMethod->blockImplementation != 0) {
                uint64_t blockResult = 0;
                const auto blockStatus = invokeGuestBlockMethod(
                    frame, hostMethod->blockImplementation, receiver,
                    blockResult);
                if (!blockStatus) return blockStatus;
                frame.generalPurpose[0] = blockResult;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            frame.scratch16 = hostMethod->hostStub
                ? hostMethod->hostFallbackImplementation
                : hostMethod->implementation;
            return core::Status::ok();
        }
#endif

        auto method = objc::resolveMethod(receiver, selector, true);
        if (!method.has_value()) {
            uint64_t isa = 0;
            uint64_t targetClass = 0;
            if (readGuestU64(frame, receiver, isa)) {
                targetClass = isa;
            } else {
#if defined(_WIN32)
                // Host-created instances of guest shadow classes keep their
                // isa in host-readable memory rather than the guest regions.
                uint64_t hostClass = 0;
                if (objc::windowsHostObjectClass(receiver, hostClass)) {
                    targetClass = hostClass;
                } else {
                    std::string className;
                    const uint64_t nameClass =
                        objc::isWindowsHostClass(
                            reinterpret_cast<void*>(receiver))
                            ? receiver
                            : hostClass;
                    (void)objc::windowsRuntimeClassName(nameClass, className);
                    const bool responds = objc::windowsObjectRespondsToSelector(
                        receiver, selector);
                    char detail[256]{};
                    std::snprintf(
                        detail, sizeof(detail),
                        " receiver=0x%llx hostClass=0x%llx trackedClass=%d responds=%d lr=0x%llx",
                        static_cast<unsigned long long>(receiver),
                        static_cast<unsigned long long>(hostClass),
                        static_cast<int>(objc::isWindowsHostClass(
                            reinterpret_cast<void*>(receiver))),
                        static_cast<int>(responds),
                        static_cast<unsigned long long>(frame.linkRegister));
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        "objc_msgSend unhandled Windows host selector " +
                            std::string(objc::selectorName(selector)) + " for " +
                            (className.empty() ? std::string("<unknown>")
                                               : className) +
                            detail);
                }
#else
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "objc_msgSend receiver is outside readable guest memory");
#endif
            }
            if (targetClass != 0) {
                method = objc::resolveMethod(targetClass, selector, false);
            }
            if ((!method.has_value() || method->implementation == 0) &&
                targetClass != 0 &&
                (selectorText == "copy" || selectorText == "mutableCopy")) {
                // NSObject's -copy/-mutableCopy are convenience wrappers over
                // -copyWithZone:/-mutableCopyWithZone:. Forward directly to
                // the guest implementation with a NULL zone.
                const uint64_t forwardedSelector = objc::internSelector(
                    selectorText == "copy" ? "copyWithZone:"
                                           : "mutableCopyWithZone:");
                auto forwarded =
                    objc::resolveWindowsHostMethod(receiver, forwardedSelector);
                if (!forwarded.has_value()) {
                    forwarded = objc::resolveMethod(
                        targetClass, forwardedSelector, false);
                }
                if (forwarded.has_value() && forwarded->implementation != 0 &&
                    forwarded->blockImplementation == 0) {
                    frame.generalPurpose[1] = forwardedSelector;
                    frame.generalPurpose[2] = 0;
                    frame.scratch16 = forwarded->implementation;
                    return core::Status::ok();
                }
            }
            if ((!method.has_value() || method->implementation == 0) &&
                targetClass != 0) {
                // NSDictionary/NSArray convenience subscript methods are
                // implemented by the primitive getters. Guest subclasses
                // (DVTFoundation's DVTMutableOrderedDictionary, ...) often
                // override only the primitive selectors.
                std::string_view forwardedName;
                if (selectorText == "objectForKeyedSubscript:") {
                    forwardedName = "objectForKey:";
                } else if (selectorText == "setObject:forKeyedSubscript:") {
                    forwardedName = "setObject:forKey:";
                } else if (selectorText == "objectAtIndexedSubscript:") {
                    forwardedName = "objectAtIndex:";
                }
                if (!forwardedName.empty()) {
                    const uint64_t forwardedSelector =
                        objc::internSelector(forwardedName);
                    auto forwarded = objc::resolveWindowsHostMethod(
                        receiver, forwardedSelector);
                    if (!forwarded.has_value()) {
                        forwarded = objc::resolveMethod(
                            targetClass, forwardedSelector, false);
                    }
                    if (forwarded.has_value() &&
                        forwarded->implementation != 0 &&
                        forwarded->blockImplementation == 0) {
                        frame.generalPurpose[1] = forwardedSelector;
                        frame.scratch16 = forwarded->implementation;
                        return core::Status::ok();
                    }
                }
            }
        }
        if (!method.has_value() || method->implementation == 0) {
#if defined(_WIN32)
            // NSObject defaults for methods that most guest classes inherit
            // without overriding. Class-specific dispatch above has already
            // handled Foundation/AppKit objects and guest overrides.
            if (selectorText == "init" || selectorText == "self" ||
                selectorText == "dealloc") {
                // NSObject's default -init/-self return the receiver and the
                // default -dealloc is a no-op when no guest override exists.
                frame.generalPurpose[0] = receiver;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "isEqual:") {
                frame.generalPurpose[0] =
                    receiver == frame.generalPurpose[2] ? 1U : 0U;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "hash") {
                frame.generalPurpose[0] =
                    static_cast<uint64_t>(std::hash<uint64_t>{}(receiver));
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "retainCount") {
                frame.generalPurpose[0] = 1;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "class") {
                uint64_t isa = 0;
                if (readGuestU64(frame, receiver, isa) && isa != 0) {
                    frame.generalPurpose[0] = isa;
                    frame.scratch16 = frame.linkRegister;
                    return core::Status::ok();
                }
            }
            if (selectorText == "superclass") {
                uint64_t isa = 0;
                if (readGuestU64(frame, receiver, isa) && isa != 0) {
                    const auto superclass = objc::windowsSuperclassToken(isa);
                    frame.generalPurpose[0] =
                        superclass.has_value() ? *superclass : 0U;
                    frame.scratch16 = frame.linkRegister;
                    return core::Status::ok();
                }
            }
            if (selectorText == "respondsToSelector:") {
                uint64_t isa = 0;
                bool responds = false;
                if (readGuestU64(frame, receiver, isa) && isa != 0) {
                    responds = objc::windowsClassInstancesRespondToSelector(
                        isa, frame.generalPurpose[2]);
                }
                if (!responds) {
                    responds = objc::windowsObjectRespondsToSelector(
                        receiver, frame.generalPurpose[2]);
                }
                frame.generalPurpose[0] = responds ? 1U : 0U;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "isMemberOfClass:" ||
                selectorText == "isKindOfClass:") {
                uint64_t isa = 0;
                const uint64_t target = frame.generalPurpose[2];
                bool matches = false;
                if (readGuestU64(frame, receiver, isa) && isa != 0) {
                    if (selectorText == "isMemberOfClass:") {
                        matches = isa == target;
                    } else {
                        uint64_t cursor = isa;
                        for (unsigned depth = 0; cursor != 0 && depth < 256;
                             ++depth) {
                            if (cursor == target) {
                                matches = true;
                                break;
                            }
                            const auto parent = objc::windowsSuperclassToken(cursor);
                            if (!parent.has_value() || *parent == cursor) break;
                            cursor = *parent;
                        }
                    }
                }
                frame.generalPurpose[0] = matches ? 1U : 0U;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "retain" || selectorText == "autorelease") {
                frame.generalPurpose[0] = receiver;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "release") {
                frame.generalPurpose[0] = receiver;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "performSelector:withObject:afterDelay:inModes:" ||
                selectorText == "performSelector:withObject:afterDelay:" ||
                selectorText == "performSelector:afterDelay:" ||
                selectorText == "performSelector:withObject:" ||
                selectorText == "performSelector:" ||
                selectorText == "performSelectorOnMainThread:withObject:waitUntilDone:" ||
                selectorText == "performSelectorOnMainThread:withObject:waitUntilDone:modes:" ||
                selectorText == "performSelector:onThread:withObject:waitUntilDone:" ||
                selectorText == "performSelector:onThread:withObject:waitUntilDone:modes:" ||
                selectorText == "performSelectorInBackground:withObject:") {
                frame.generalPurpose[0] = 0;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "cancelPreviousPerformRequestsWithTarget:selector:object:" ||
                selectorText == "cancelPreviousPerformRequestsWithTarget:") {
                frame.generalPurpose[0] = 0;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText == "description" ||
                selectorText == "debugDescription") {
                std::string className;
                uint64_t hostClass = 0;
                if (objc::windowsHostObjectClass(receiver, hostClass)) {
                    (void)objc::windowsRuntimeClassName(hostClass, className);
                } else {
                    uint64_t isa = 0;
                    if (readGuestU64(frame, receiver, isa)) {
                        (void)objc::windowsRuntimeClassName(isa, className);
                    }
                }
                char addressText[32]{};
                std::snprintf(addressText, sizeof(addressText), "0x%llx",
                              static_cast<unsigned long long>(receiver));
                frame.generalPurpose[0] =
                    detail::win32FoundationStringConstant(
                        "<" + (className.empty() ? std::string("NSObject")
                                                 : className) +
                        ": " + addressText + ">");
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            if (selectorText != "init" &&
                objc::isWindowsHostCompatibilityStubClass(receiver)) {
                frame.generalPurpose[0] = 0;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
#endif
        }
        if (!method.has_value() || method->implementation == 0) {
            // Name the selector and both addresses: an unresolved guest method
            // is the first executable blocker for many guests, and "could not
            // resolve" alone does not identify the class the loader should have
            // registered.
            uint64_t isa = 0;
            std::string className;
#if defined(_WIN32)
            if (readGuestU64(frame, receiver, isa)) {
                (void)objc::windowsRuntimeClassName(isa, className);
            } else if (uint64_t hostClass = 0;
                       objc::windowsHostObjectClass(receiver, hostClass)) {
                (void)objc::windowsRuntimeClassName(hostClass, className);
            }
#else
            (void)readGuestU64(frame, receiver, isa);
#endif
            char receiverText[24] = {};
            char isaText[24] = {};
            char returnText[24] = {};
            std::snprintf(receiverText, sizeof(receiverText), "0x%llx",
                          static_cast<unsigned long long>(receiver));
            std::snprintf(isaText, sizeof(isaText), "0x%llx",
                          static_cast<unsigned long long>(isa));
            std::snprintf(returnText, sizeof(returnText), "0x%llx",
                          static_cast<unsigned long long>(frame.linkRegister));
            char detail[512]{};
#if defined(_WIN32)
            MEMORY_BASIC_INFORMATION info{};
            char modulePath[MAX_PATH]{};
            uint64_t probes[4]{};
            SIZE_T readBytes = 0;
            const bool readable = ReadProcessMemory(
                GetCurrentProcess(), reinterpret_cast<const void*>(receiver),
                probes, sizeof(probes), &readBytes) != FALSE;
            if (VirtualQuery(reinterpret_cast<const void*>(receiver), &info,
                             sizeof(info)) != 0) {
                HMODULE module = nullptr;
                if (GetModuleHandleExA(
                        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                        reinterpret_cast<LPCSTR>(receiver), &module) != 0 &&
                    module != nullptr) {
                    GetModuleFileNameA(module, modulePath, MAX_PATH);
                }
            }
            const auto arena = detail::win32FoundationRuntimeData();
            std::snprintf(detail, sizeof(detail),
                          " mem=%d/%llu words=%llx,%llx,%llx,%llx base=%p module=%s strArena=%#llx+%#llx dataArena=%#llx+%#llx",
                          readable ? 1 : 0,
                          static_cast<unsigned long long>(readBytes),
                          static_cast<unsigned long long>(probes[0]),
                          static_cast<unsigned long long>(probes[1]),
                          static_cast<unsigned long long>(probes[2]),
                          static_cast<unsigned long long>(probes[3]),
                          info.AllocationBase, modulePath,
                          static_cast<unsigned long long>(arena.stringArenaAddress),
                          static_cast<unsigned long long>(arena.stringArenaSize),
                          static_cast<unsigned long long>(arena.dataArenaAddress),
                          static_cast<unsigned long long>(arena.dataArenaSize));
#endif
            return core::Status::error(
                core::StatusCode::Unsupported,
                "objc_msgSend could not resolve guest method " +
                    std::string(objc::selectorName(selector)) +
                    " receiver=" + receiverText + " isa=" + isaText +
                    (className.empty() ? std::string() : " class=" + className) +
                    " lr=" + returnText + detail);
        }
        if (method->blockImplementation != 0) {
            uint64_t blockResult = 0;
            const auto blockStatus = invokeGuestBlockMethod(
                frame, method->blockImplementation, receiver, blockResult);
            if (!blockStatus) return blockStatus;
            frame.generalPurpose[0] = blockResult;
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        frame.scratch16 = method->implementation;
        return core::Status::ok();
    };
    compatibilityHostCalls_["objc_msgSend"] =
        CompatibilityHostCall{objcMessageABI, objcMessageHandler, 0, false, true};
    compatibilityHostCalls_["_objc_msgSend"] =
        CompatibilityHostCall{objcMessageABI, objcMessageHandler, 0, false, true};

    const auto objcSuperABI = exec::darwinBridgeABIForSymbol("_objc_msgSendSuper2");
    const exec::AArch64TypedHostCallHandler objcSuperHandler = [this](auto& frame) {
        const uint64_t superAddress = frame.generalPurpose[0];
        const uint64_t selector = frame.generalPurpose[1];
        uint64_t receiver = 0;
        uint64_t currentClass = 0;
        if (!readGuestU64(frame, superAddress, receiver) ||
            !readGuestU64(frame, superAddress + sizeof(uint64_t), currentClass)) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "objc_msgSendSuper2 descriptor is outside readable guest memory");
        }
        if (receiver == 0) {
            // Darwin's objc_msgSend nil-receiver path zeroes x0/x1 and the
            // floating-point return registers so small struct returns such as
            // NSRange observe {0, 0} instead of stale argument registers.
            frame.generalPurpose[0] = 0;
            frame.generalPurpose[1] = 0;
            for (auto& vector : frame.vectors) vector = {};
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
#if defined(_WIN32)
        auto superInitializationStatus =
            ensureGuestClassInitialized(frame, receiver);
        if (!superInitializationStatus) {
            frame.scratch16 = frame.linkRegister;
            return superInitializationStatus;
        }
#endif
        if (std::getenv("MOSAIC_TRACE_SUPER") != nullptr) {
            uint64_t isa = 0;
            const bool guestRead = readGuestU64(frame, receiver, isa);
            uint64_t hostIsa = 0;
            const bool hostRead = exec::isHostReadableRange(receiver, 8);
            if (hostRead) std::memcpy(&hostIsa, reinterpret_cast<const void*>(receiver), 8);
            std::fprintf(stderr,
                         "[MosaicSuper] recv=0x%llx isa=0x%llx guestRead=%d hostRead=%d hostIsa=0x%llx cls=0x%llx sel=%.*s\n",
                         static_cast<unsigned long long>(receiver),
                         static_cast<unsigned long long>(isa),
                         guestRead ? 1 : 0, hostRead ? 1 : 0,
                         static_cast<unsigned long long>(hostIsa),
                         static_cast<unsigned long long>(currentClass),
                         static_cast<int>(objc::selectorName(selector).size()),
                         objc::selectorName(selector).data());
            uint64_t values[8]{};
            bool ok = true;
            for (size_t i = 0; i < 8; ++i) {
                ok = ok && readGuestU64(frame, currentClass + 0x50 + i * 8, values[i]);
            }
            uint64_t wvd[8]{};
            bool wok = true;
            for (size_t i = 0; i < 8; ++i) {
                wok = wok && readGuestU64(frame, currentClass + 0x29710 + i * 8, wvd[i]);
            }
            std::fprintf(stderr,
                         "[MosaicMeta] ok=%d offs=%llx,%llx,%llx,%llx,%llx,%llx,%llx,%llx wok=%d wvd=%llx,%llx,%llx,%llx,%llx,%llx,%llx,%llx\n",
                         ok ? 1 : 0,
                         (unsigned long long)values[0], (unsigned long long)values[1],
                         (unsigned long long)values[2], (unsigned long long)values[3],
                         (unsigned long long)values[4], (unsigned long long)values[5],
                         (unsigned long long)values[6], (unsigned long long)values[7],
                         wok ? 1 : 0,
                         (unsigned long long)wvd[0], (unsigned long long)wvd[1],
                         (unsigned long long)wvd[2], (unsigned long long)wvd[3],
                         (unsigned long long)wvd[4], (unsigned long long)wvd[5],
                         (unsigned long long)wvd[6], (unsigned long long)wvd[7]);
            std::fflush(stderr);
        }
        const auto superclass = objc::superclassAddress(currentClass);
        if (!superclass.has_value() || *superclass == 0) {
            std::string className;
#if defined(_WIN32)
            (void)objc::windowsRuntimeClassName(currentClass, className);
#endif
            char detail[256]{};
            std::snprintf(
                detail, sizeof(detail),
                " selector=%s receiver=0x%llx currentClass=0x%llx class=%s lr=0x%llx",
                std::string(objc::selectorName(selector)).c_str(),
                static_cast<unsigned long long>(receiver),
                static_cast<unsigned long long>(currentClass),
                className.empty() ? "<unknown>" : className.c_str(),
                static_cast<unsigned long long>(frame.linkRegister));
            return core::Status::error(core::StatusCode::Unsupported,
                                       "objc_msgSendSuper2 has no resolvable superclass" +
                                           std::string(detail));
        }
        const bool classMethod = objc::superclassAddress(receiver).has_value();
        const auto method = objc::resolveMethod(*superclass, selector, classMethod);
        if (method.has_value() && method->implementation != 0) {
            frame.generalPurpose[0] = receiver;
            if (method->blockImplementation != 0) {
                uint64_t blockResult = 0;
                const auto blockStatus = invokeGuestBlockMethod(
                    frame, method->blockImplementation, receiver, blockResult);
                if (!blockStatus) return blockStatus;
                frame.generalPurpose[0] = blockResult;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            frame.scratch16 = method->implementation;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = receiver;
#if defined(_WIN32)
        bool foundationHandled = false;
        auto foundationStatus = detail::dispatchWin32FoundationSuperMessage(
            frame, *superclass, foundationHandled);
        if (!foundationStatus || foundationHandled) {
            frame.scratch16 = frame.linkRegister;
            return foundationStatus;
        }
        bool appKitHandled = false;
        auto appKitStatus = appKit_.dispatchCompatibilitySuperMessage(
            frame, *superclass, appKitHandled);
        if (!appKitStatus || appKitHandled) {
            frame.scratch16 = frame.linkRegister;
            return appKitStatus;
        }
#endif
        char detail[160]{};
        std::snprintf(
            detail, sizeof(detail),
            " selector=%s currentClass=0x%llx lr=0x%llx",
            std::string(objc::selectorName(selector)).c_str(),
            static_cast<unsigned long long>(currentClass),
            static_cast<unsigned long long>(frame.linkRegister));
        return core::Status::error(
            core::StatusCode::Unsupported,
            "objc_msgSendSuper2 could not resolve guest method" +
                std::string(detail));
    };
    compatibilityHostCalls_["objc_msgSendSuper2"] =
        CompatibilityHostCall{objcSuperABI, objcSuperHandler, 0, false, true};
    compatibilityHostCalls_["_objc_msgSendSuper2"] =
        CompatibilityHostCall{objcSuperABI, objcSuperHandler, 0, false, true};
    const exec::AArch64TypedHostCallHandler objcLegacySuperHandler = [this](auto& frame) {
        const uint64_t superAddress = frame.generalPurpose[0];
        const uint64_t selector = frame.generalPurpose[1];
        uint64_t receiver = 0;
        uint64_t superClass = 0;
        if (!readGuestU64(frame, superAddress, receiver) ||
            !readGuestU64(frame, superAddress + sizeof(uint64_t), superClass)) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "objc_msgSendSuper descriptor is outside readable guest memory");
        }
        if (receiver == 0) {
            // Darwin's objc_msgSend nil-receiver path zeroes x0/x1 and the
            // floating-point return registers so small struct returns such as
            // NSRange observe {0, 0} instead of stale argument registers.
            frame.generalPurpose[0] = 0;
            frame.generalPurpose[1] = 0;
            for (auto& vector : frame.vectors) vector = {};
            frame.scratch16 = frame.linkRegister;
            return core::Status::ok();
        }
        const bool classMethod = objc::superclassAddress(receiver).has_value();
        const auto method = objc::resolveMethod(superClass, selector, classMethod);
        if (method.has_value() && method->implementation != 0) {
            frame.generalPurpose[0] = receiver;
            if (method->blockImplementation != 0) {
                uint64_t blockResult = 0;
                const auto blockStatus = invokeGuestBlockMethod(
                    frame, method->blockImplementation, receiver, blockResult);
                if (!blockStatus) return blockStatus;
                frame.generalPurpose[0] = blockResult;
                frame.scratch16 = frame.linkRegister;
                return core::Status::ok();
            }
            frame.scratch16 = method->implementation;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = receiver;
#if defined(_WIN32)
        bool foundationHandled = false;
        auto foundationStatus = detail::dispatchWin32FoundationSuperMessage(
            frame, superClass, foundationHandled);
        if (!foundationStatus || foundationHandled) {
            frame.scratch16 = frame.linkRegister;
            return foundationStatus;
        }
        bool appKitHandled = false;
        auto appKitStatus = appKit_.dispatchCompatibilitySuperMessage(
            frame, superClass, appKitHandled);
        if (!appKitStatus || appKitHandled) {
            frame.scratch16 = frame.linkRegister;
            return appKitStatus;
        }
#endif
        return core::Status::error(core::StatusCode::Unsupported,
                                   "objc_msgSendSuper could not resolve guest method");
    };
    compatibilityHostCalls_["objc_msgSendSuper"] =
        CompatibilityHostCall{objcSuperABI, objcLegacySuperHandler, 0, false, true};
    compatibilityHostCalls_["_objc_msgSendSuper"] =
        CompatibilityHostCall{objcSuperABI, objcLegacySuperHandler, 0, false, true};

    const auto objcAllocABI = exec::darwinBridgeABIForSymbol("objc_alloc");
    const exec::AArch64TypedHostCallHandler objcAllocHandler = [this](auto& frame) {
        uint64_t object = 0;
#if defined(_WIN32)
        const bool foundationAllocated =
            detail::allocateWin32FoundationObject(frame.generalPurpose[0], object);
#else
        const bool foundationAllocated = false;
#endif
        if (!foundationAllocated &&
            !appKit_.allocateCompatibilityObject(frame.generalPurpose[0], object)) {
#if defined(_WIN32)
            object = reinterpret_cast<uint64_t>(objc::createWindowsGuestObject(
                frame.generalPurpose[0]));
#endif
        }
        if (object == 0) {
            std::string detail;
            const uint64_t classToken = frame.generalPurpose[0];
            std::string className;
            if (objc::windowsRuntimeClassName(classToken, className) &&
                !className.empty()) {
                detail = " class=" + className;
            }
            char tokenText[64]{};
            std::snprintf(tokenText, sizeof(tokenText), " token=0x%llx",
                          static_cast<unsigned long long>(classToken));
            detail += tokenText;
            return core::Status::error(
                core::StatusCode::Unsupported,
                "objc_alloc class is not provided by a translated runtime" + detail);
        }
        frame.generalPurpose[0] = object;
        return core::Status::ok();
    };
    compatibilityHostCalls_["objc_alloc"] =
        CompatibilityHostCall{objcAllocABI, objcAllocHandler, 0, false, false};
    compatibilityHostCalls_["_objc_alloc"] =
        CompatibilityHostCall{objcAllocABI, objcAllocHandler, 0, false, false};

    exec::TranslatedBridgeABI bootstrapABI;
    bootstrapABI.callingConvention = exec::TranslatedBridgeCallingConvention::DarwinC;
    bootstrapABI.result = exec::TranslatedBridgeValueClass::GPR;
    bootstrapABI.argumentCount = 3;
    bootstrapABI.arguments[0] = exec::TranslatedBridgeValueClass::GPR;
    bootstrapABI.arguments[1] = exec::TranslatedBridgeValueClass::GPR;
    bootstrapABI.arguments[2] = exec::TranslatedBridgeValueClass::GPR;
    const exec::AArch64TypedHostCallHandler bootstrapHandler = [](auto& frame) {
        frame.generalPurpose[0] = static_cast<uint64_t>(xpc::mosaic_bootstrap_look_up(
            static_cast<mach_port_t>(frame.generalPurpose[0]),
            reinterpret_cast<const char*>(frame.generalPurpose[1]),
            reinterpret_cast<mach_port_t*>(frame.generalPurpose[2])));
        return core::Status::ok();
    };
    const auto bootstrapAddress =
        reinterpret_cast<uint64_t>(&xpc::mosaic_bootstrap_look_up);
    registerCompatibilityHostCall("bootstrap_look_up", bootstrapABI, bootstrapHandler,
                                  bootstrapAddress);
    registerCompatibilityHostCall("_bootstrap_look_up", bootstrapABI, bootstrapHandler,
                                  bootstrapAddress);

    exec::TranslatedBridgeABI xpcCreateABI;
    xpcCreateABI.callingConvention = exec::TranslatedBridgeCallingConvention::DarwinC;
    xpcCreateABI.result = exec::TranslatedBridgeValueClass::GPR;
    xpcCreateABI.argumentCount = 2;
    xpcCreateABI.arguments[0] = exec::TranslatedBridgeValueClass::GPR;
    xpcCreateABI.arguments[1] = exec::TranslatedBridgeValueClass::GPR;
    const exec::AArch64TypedHostCallHandler xpcCreateHandler = [](auto& frame) {
        frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
            xpc::mosaic_xpc_connection_create(
                reinterpret_cast<const char*>(frame.generalPurpose[0]),
                reinterpret_cast<dispatch_queue_t>(frame.generalPurpose[1])));
        return core::Status::ok();
    };
    const auto xpcCreateAddress =
        reinterpret_cast<uint64_t>(&xpc::mosaic_xpc_connection_create);
    registerCompatibilityHostCall("xpc_connection_create", xpcCreateABI, xpcCreateHandler,
                                  xpcCreateAddress);
    registerCompatibilityHostCall("_xpc_connection_create", xpcCreateABI, xpcCreateHandler,
                                  xpcCreateAddress);

    exec::TranslatedBridgeABI xpcMachABI = bootstrapABI;
    const exec::AArch64TypedHostCallHandler xpcMachHandler = [](auto& frame) {
        frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
            xpc::mosaic_xpc_connection_create_mach_service(
                reinterpret_cast<const char*>(frame.generalPurpose[0]),
                reinterpret_cast<dispatch_queue_t>(frame.generalPurpose[1]),
                frame.generalPurpose[2]));
        return core::Status::ok();
    };
    const auto xpcMachAddress = reinterpret_cast<uint64_t>(
        &xpc::mosaic_xpc_connection_create_mach_service);
    registerCompatibilityHostCall("xpc_connection_create_mach_service", xpcMachABI,
                                  xpcMachHandler, xpcMachAddress);
    registerCompatibilityHostCall("_xpc_connection_create_mach_service", xpcMachABI,
                                  xpcMachHandler, xpcMachAddress);

    if (const char* directory = std::getenv("MOSAIC_SUPPORT_PACK_DIR");
        directory != nullptr && directory[0] != '\0') {
        // Support-pack service contracts are useful for local providers and
        // negative knowledge, but unsigned pack metadata does not authorize
        // host-launchd access. The default bridge therefore keeps host exposure
        // disabled unless a trusted caller explicitly opts in elsewhere.
        (void)loadAndApplyDefaultGuestServiceSupportPacks(directory);
    }
}

core::Status ApplicationRuntime::executeMain(const std::string& bundlePath,
                                             const std::vector<std::string>& arguments,
                                             ExecutionResult& out) const {
    return executeMainImpl(bundlePath, arguments, nullptr, true, out);
}

core::Status ApplicationRuntime::executeImportedGuest(
    const std::string& bundlePath, const std::vector<std::string>& arguments,
    ExecutionResult& out) const {
    return executeMainImpl(bundlePath, arguments, nullptr, true, out, true);
}

core::Status ApplicationRuntime::probeInitialization(
    const std::string& bundlePath, ExecutionResult& out) const {
    return executeMainImpl(bundlePath, {}, nullptr, false, out);
}

core::Status ApplicationRuntime::executeAOTImage(const std::string& bundlePath,
                                                 const std::string& aotImagePath,
                                                 const std::vector<std::string>& arguments,
                                                 ExecutionResult& out) const {
    return executeMainImpl(bundlePath, arguments, &aotImagePath, true, out);
}

ExecutionPlan ApplicationRuntime::planExecution(
    const compatibility::CompatibilityReport& report,
    const exec::ProviderRegistry& providers,
    const compatibility::ProcessBackendCapabilities& processCapabilities) const {
    ExecutionPlanner planner;
    auto plan = planner.plan(report.state, report.executionPreference, providers.snapshots());
    plan.processSemantics = report.processSemantics;
    plan.processBackend = compatibility::planProcessBackend(
        report.processSemantics, processCapabilities);
    return plan;
}

core::Status ApplicationRuntime::executeMainImpl(const std::string& bundlePath,
                                                 const std::vector<std::string>& arguments,
                                                 const std::string* aotImagePath,
                                                 bool invokeMain,
                                                 ExecutionResult& out,
                                                 bool allowImportedGuestSignatures) const {
    emitInitializationTrace("process-start", "@main");
#if defined(_WIN32)
    startRecentSelectorWatchdog();
#endif
    LaunchPlan plan;
#if defined(__APPLE__)
    const bool allowUnverifiedSignatures = !invokeMain || allowImportedGuestSignatures;
#else
    const bool allowUnverifiedSignatures = true;
    (void)allowImportedGuestSignatures;
#endif
    auto status = preflightImpl(bundlePath, plan, allowUnverifiedSignatures);
    if (!status) {
        return status;
    }
    const char* auditPathForMappings = std::getenv("MOSAIC_IMPORT_AUDIT");
    const bool auditOnlyRun = auditPathForMappings != nullptr &&
                              auditPathForMappings[0] != '\0';
    if (!auditOnlyRun) {
        if (plan.mainImage.sharedCacheExtracted) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "shared-cache-extracted Mach-O image requires dyld shared-cache "
                "slide-info/fixup reconstruction for relocation or execution: " +
                    plan.application.executablePath);
        }
        for (const auto& guestPlan : plan.guestImages) {
            if (guestPlan.image.sharedCacheExtracted) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "shared-cache-extracted Mach-O image requires dyld shared-cache "
                    "slide-info/fixup reconstruction for relocation or execution: " +
                        guestPlan.path);
            }
        }
    }
    emitInitializationTrace(
        "application-info", {}, {}, {}, std::nullopt,
        plan.application.bundleIdentifier, plan.application.version);
    if (executionProvider_ == nullptr || !executionProvider_->isAvailable()) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "no native execution provider is available");
    }
    if (!executionProvider_->prepare() ||
        !executionProvider_->enableForProcess(platform::currentProcessId())) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "execution provider could not enable the current process");
    }
    const auto executionCapabilities = executionProvider_->capabilities();
    auto executableMemory = std::make_shared<exec::ExecutableMemory>();
    if (aotImagePath != nullptr) {
        aot::AOTImageBuilder builder;
        aot::AOTHeader describedHeader;
        std::vector<aot::AOTSegmentDescriptor> aotSegments;
        status = builder.describe(*aotImagePath, describedHeader, aotSegments);
        if (!status) {
            return status;
        }
        if (!executionCapabilities.fileBackedExec) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "the selected execution provider cannot run file-backed AOT images");
        }
        if (!plan.guestImages.empty()) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "AOT v2 currently requires a self-contained app without guest dylibs");
        }
        if (describedHeader.imageSize != plan.mappedImageSize) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "AOT image layout does not match the selected application");
        }
        uint64_t preferredBaseAddress = std::numeric_limits<uint64_t>::max();
        for (const auto& segment : plan.mainImage.segments) {
            if (segment.virtualSize != 0 && segment.name != "__PAGEZERO") {
                preferredBaseAddress =
                    std::min(preferredBaseAddress, segment.virtualAddress);
            }
        }
        if (preferredBaseAddress == std::numeric_limits<uint64_t>::max() ||
            !plan.entryPointAddress.has_value() ||
            *plan.entryPointAddress < preferredBaseAddress ||
            describedHeader.entryPointAddress < describedHeader.baseAddress) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "AOT image has an invalid entry point");
        }
        const uint64_t expectedEntryOffset =
            *plan.entryPointAddress - preferredBaseAddress;
        const uint64_t aotEntryOffset = describedHeader.entryPointAddress != 0
            ? describedHeader.entryPointAddress - describedHeader.baseAddress
            : 0;
        if (expectedEntryOffset != aotEntryOffset) {
            return core::Status::error(
                core::StatusCode::IntegrityFailure,
                "AOT entry point does not match the selected application");
        }
        status = executableMemory->allocateFromFile(
            static_cast<size_t>(describedHeader.imageSize), aotImagePath->c_str(),
            describedHeader.payloadOffset);
        if (!status) {
            return status;
        }
    } else {
        status = executableMemory->allocate(plan.mappedImageSize, executionCapabilities);
        if (!status) {
            return status;
        }
    }
    std::vector<std::shared_ptr<exec::ExecutableMemory>> guestMemories;
    std::unordered_map<std::string, uint64_t> guestLoadAddresses;
    // An import audit stops before guest memory is installed, so the
    // execution mappings would only double the peak footprint of a
    // full-closure audit.
    if (!auditOnlyRun) {
        guestMemories.reserve(plan.guestImages.size());
        for (const auto& guestPlan : plan.guestImages) {
            auto guestMemory = std::make_shared<exec::ExecutableMemory>();
            status = guestMemory->allocate(guestPlan.mappedImageSize, executionCapabilities);
            if (!status) {
                return status;
            }
            guestLoadAddresses.emplace(guestPlan.path, guestMemory->baseAddress());
            guestMemories.push_back(std::move(guestMemory));
        }
    }
    std::unique_ptr<exec::AArch64HostCallBridge> translatedBridge;
#if defined(_WIN32)
    std::shared_ptr<detail::Win32LibSystemProviderState> win32SystemProviderState;
#endif
    if (executionProvider_->kind() == exec::ProviderKind::Arm64DBT) {
        translatedBridge = std::make_unique<exec::AArch64HostCallBridge>();
#if defined(_WIN32)
        win32SystemProviderState = detail::makeWin32LibSystemProviderState();
        objc::setWindowsGuestObjectMemoryHooks(
            [](size_t size, size_t alignment) -> uint64_t {
                const auto state = detail::win32LibSystemActiveProviderState();
                return detail::win32LibSystemAllocateGuestMemory(
                    state, size, alignment);
            },
            [](uint64_t address) -> bool {
                const auto state = detail::win32LibSystemActiveProviderState();
                return detail::win32LibSystemReleaseGuestMemory(state,
                                                                address);
            });
#endif
    }
    PreparedApplication prepared;
    status = prepareAtAddresses(bundlePath, executableMemory->baseAddress(),
                                guestLoadAddresses, prepared, allowUnverifiedSignatures,
                                translatedBridge.get()
#if defined(_WIN32)
                                , win32SystemProviderState
#endif
                                );
    if (!status) {
        return status;
    }
    // Import audit (mosaic-run --prepare --import-audit): the closure was
    // linked through the real execution-path resolver, including translated
    // host providers, with unresolved imports recorded and bound to 0. Stop
    // before any guest memory is installed or guest code runs.
    if (const char* importAudit = std::getenv("MOSAIC_IMPORT_AUDIT");
        importAudit != nullptr && importAudit[0] != '\0') {
        out.plan = prepared.plan;
        out.fixupCount = prepared.fixups.fixups.size();
        out.guestImageCount = prepared.guestImages.size();
        for (const auto& guest : prepared.guestImages) out.fixupCount += guest.fixups.fixups.size();
        emitInitializationTrace("import-audit-complete", "@closure");
        return core::Status::ok();
    }
    emitInitializationTrace("protect-enter", "@closure");
    for (size_t index = 0; index < prepared.guestImages.size(); ++index) {
        status = guestMemories[index]->installAndProtect(prepared.guestImages[index].image);
        if (!status) {
            return status;
        }
    }
    if (aotImagePath != nullptr) {
        status = executableMemory->installAOTDataAndProtect(prepared.image);
    } else {
        status = executableMemory->installAndProtect(prepared.image);
    }
    if (!status) {
        return status;
    }
    emitInitializationTrace("protect-complete", "@closure");
    if (executionCapabilities.scriptedRegions) {
        exec::detachScriptedRegions();
    }
    std::vector<std::shared_ptr<exec::ExecutableMemory>> retainedMemories;
    retainedMemories.reserve(guestMemories.size() + 1);
    retainedMemories.insert(retainedMemories.end(), guestMemories.begin(),
                            guestMemories.end());
    retainedMemories.push_back(executableMemory);
    retainExecution(std::move(retainedMemories),
                    std::move(prepared.retainedRuntimeObjects));

    // From this point forward Objective-C +load methods, native initializers,
    // guest main and worker threads need one runner-scoped virtual namespace.
    xpc::ScopedGuestIPCBridge guestIPC(xpc::defaultGuestIPCBridge());

    emitInitializationTrace("unwind-register-enter", "@closure");
    size_t unwindImageCount = 0;
    for (const auto& guest : prepared.guestImages) {
        bool registered = false;
        status = registerGuestUnwindInfo(guest.image, registered);
        if (!status) {
            return status;
        }
        unwindImageCount += registered ? 1 : 0;
    }
    bool mainUnwindRegistered = false;
    status = registerGuestUnwindInfo(prepared.image, mainUnwindRegistered);
    if (!status) {
        return status;
    }
    unwindImageCount += mainUnwindRegistered ? 1 : 0;
    emitInitializationTrace("unwind-register-complete", "@closure", {}, {}, unwindImageCount);
    emitInitializationTrace("objc-register-enter", "@closure");
    for (auto& guest : prepared.guestImages) {
        if (detail::initializationTraceEnabled()) {
            std::fprintf(stderr, "[MosaicImage] path=%s base=0x%llx size=0x%llx\n",
                         guest.plan.path.c_str(),
                         static_cast<unsigned long long>(guest.image.loadAddress()),
                         static_cast<unsigned long long>(guest.image.virtualSpanSize()));
        }
        emitInitializationTrace("objc-register-image-enter", guest.plan.path);
        status = objc::registerImage(guest.image, guest.objectiveC);
        if (!status) {
            return status;
        }
        emitInitializationTrace("objc-register-image-complete", guest.plan.path, {}, {},
                                guest.objectiveC.classesRegistered);
    }
    emitInitializationTrace("objc-register-image-enter", "@main");
    status = objc::registerImage(prepared.image, prepared.objectiveC);
    if (!status) {
        return status;
    }
    emitInitializationTrace("objc-register-image-complete", "@main", {}, {},
                            prepared.objectiveC.classesRegistered);
    emitInitializationTrace("objc-register-complete", "@closure");
    std::vector<std::string> ownedArguments;
    ownedArguments.reserve(arguments.size() + 1);
    ownedArguments.push_back(prepared.plan.application.executablePath);
    ownedArguments.insert(ownedArguments.end(), arguments.begin(), arguments.end());
    std::vector<char*> argumentPointers;
    std::vector<const char*> initializerArgumentPointers;
    argumentPointers.reserve(ownedArguments.size() + 1);
    initializerArgumentPointers.reserve(ownedArguments.size() + 1);
    for (auto& argument : ownedArguments) {
        argumentPointers.push_back(argument.data());
        initializerArgumentPointers.push_back(argument.c_str());
    }
    argumentPointers.push_back(nullptr);
    initializerArgumentPointers.push_back(nullptr);
    const char** initializerArguments = initializerArgumentPointers.data();
    auto environmentEntries = platform::environmentPointers();
    const char** initializerEnvironment = environmentEntries.data();
    std::string programName =
        std::filesystem::path(prepared.plan.application.executablePath)
            .filename()
            .string();
    const char* programNamePointer = programName.c_str();
    std::string executableApple =
        "executable_path=" + prepared.plan.application.executablePath;
    const char* appleValues[]{executableApple.c_str(), nullptr};
    int initializerArgumentCount = static_cast<int>(ownedArguments.size());
    GuestProgramVariables programVariables{
        reinterpret_cast<const void*>(prepared.image.loadAddress()),
        &initializerArgumentCount, &initializerArguments,
        &initializerEnvironment, &programNamePointer};
    const GuestInitializerContext initializerContext{
        initializerArgumentCount, initializerArguments,
        initializerEnvironment, appleValues, &programVariables};
    std::vector<char*> mainEnvironmentPointers;
    mainEnvironmentPointers.reserve(environmentEntries.size());
    for (const char* entry : environmentEntries) {
        mainEnvironmentPointers.push_back(const_cast<char*>(entry));
    }
#if defined(_WIN32)
    if (win32SystemProviderState != nullptr) {
        detail::configureWin32LibSystemProcessInfo(
            win32SystemProviderState, &initializerArgumentCount,
            &initializerArguments, mainEnvironmentPointers.data(),
            programNamePointer,
            prepared.plan.application.executablePath.c_str(),
            reinterpret_cast<const void*>(prepared.image.loadAddress()));
    }
#endif

    emitInitializationTrace("foundation-context-enter", "@main");
#if defined(_WIN32)
    status = detail::win32CoreFoundationSetApplicationContext(
        prepared.plan.application.bundlePath,
        prepared.plan.application.executablePath,
        prepared.plan.application.bundleIdentifier);
    if (!status) {
        return status;
    }
    detail::win32FoundationSetProcessName(programName);
    detail::win32FoundationSetApplicationContext(
        prepared.plan.application.bundlePath,
        prepared.plan.application.executablePath,
        prepared.plan.application.bundleIdentifier);
    appKit_.setBundlePath(prepared.plan.application.bundlePath);
#endif
    status = foundation::FoundationOverlay::setGuestMainBundle(
        prepared.plan.application.bundlePath);
    if (!status) {
        return status;
    }
    status = foundation::FoundationOverlay::setGuestProcessArguments(ownedArguments);
    if (!status) {
        return status;
    }
    emitInitializationTrace("foundation-context-complete", "@main");
    if (!prepared.image.entryPointAddress().has_value()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "prepared image has no callable entry point");
    }

    std::unique_ptr<exec::AArch64GuestExecutor> translatedExecutor;
    exec::GuestStack translatedStack;
    std::vector<exec::AArch64GuestMemoryRegion> translatedMemory;
    std::vector<TranslatedTerminator> translatedTerminators;
    uint64_t translatedStackPointer = 0;
    if (executionProvider_->kind() == exec::ProviderKind::Arm64DBT) {
        translatedExecutor = exec::makeDynarmicAArch64GuestExecutor();
        if (translatedExecutor == nullptr) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "ARM64 DBT provider has no guest executor");
        }

        constexpr size_t kDefaultGuestStackBytes = 8U * 1024U * 1024U;
        constexpr uint64_t kMaximumGuestStackBytes = 64ULL * 1024ULL * 1024ULL;
        size_t stackBytes = kDefaultGuestStackBytes;
        if (prepared.image.info().entryPointStackSize.has_value() &&
            *prepared.image.info().entryPointStackSize > stackBytes) {
            if (*prepared.image.info().entryPointStackSize > kMaximumGuestStackBytes) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "Mach-O requests an excessively large guest stack");
            }
            stackBytes = static_cast<size_t>(*prepared.image.info().entryPointStackSize);
        }
        status = exec::GuestStack::allocate(stackBytes, translatedStack);
        if (!status) return status;
        status = translatedStack.alignCursor(16U);
        if (!status) return status;
        translatedStackPointer = reinterpret_cast<uint64_t>(translatedStack.cursor());

        for (const auto& guest : prepared.guestImages) {
            status = appendImageMemoryRegions(guest.image, translatedMemory);
            if (!status) return status;
        }
        status = appendImageMemoryRegions(prepared.image, translatedMemory);
        if (!status) return status;
        translatedMemory.push_back({
            reinterpret_cast<uint64_t>(translatedStack.usableBegin()),
            translatedStack.usableBegin(),
            static_cast<size_t>(translatedStack.usableEnd() - translatedStack.usableBegin()),
            exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write});
        if (translatedBridge != nullptr && !translatedBridge->empty()) {
            translatedMemory.push_back(translatedBridge->memoryRegion());
        }
#if defined(_WIN32)
        if (const uint64_t stubAddress = objc::windowsGuestStubCodeAddress();
            stubAddress != 0) {
            translatedMemory.push_back({
                stubAddress, reinterpret_cast<uint8_t*>(stubAddress),
                objc::windowsGuestStubCodeSize(),
                exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Execute});
        }
#endif
        for (const auto& [name, data] : compatibilityDataSymbols_) {
            (void)name;
            translatedMemory.push_back({
                data.address,
                reinterpret_cast<uint8_t*>(data.address),
                data.size,
                data.access});
        }
#if defined(_WIN32)
        const auto coreFoundationData = detail::win32CoreFoundationRuntimeData();
        if (coreFoundationData.arenaAddress != 0 && coreFoundationData.arenaSize != 0) {
            appendReadWriteHostRegion(reinterpret_cast<void*>(coreFoundationData.arenaAddress),
                                      coreFoundationData.arenaSize, translatedMemory);
        }
        const auto coreGraphicsData = detail::win32CoreGraphicsRuntimeData();
        if (coreGraphicsData.address != 0 && coreGraphicsData.size != 0) {
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(coreGraphicsData.address),
                                     coreGraphicsData.size, translatedMemory);
        }
        const auto openGLData = detail::win32OpenGLProviderData();
        if (openGLData.arenaAddress != 0 && openGLData.arenaSize != 0) {
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(openGLData.arenaAddress),
                                     openGLData.arenaSize, translatedMemory);
        }
        const auto cglData = detail::win32CGLProviderData();
        if (cglData.address != 0 && cglData.size != 0) {
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(cglData.address),
                                     cglData.size, translatedMemory);
        }
        const auto libObjCData = detail::win32LibObjCProviderData();
        if (libObjCData.address != 0 && libObjCData.size != 0) {
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(libObjCData.address),
                                     libObjCData.size, translatedMemory);
        }
        const auto foundationData = detail::win32FoundationRuntimeData();
        if (foundationData.stringArenaAddress != 0 && foundationData.stringArenaSize != 0) {
            appendReadOnlyHostRegion(
                reinterpret_cast<const void*>(foundationData.stringArenaAddress),
                foundationData.stringArenaSize, translatedMemory);
        }
        if (foundationData.dataArenaAddress != 0 && foundationData.dataArenaSize != 0) {
            appendReadWriteHostRegion(
                reinterpret_cast<void*>(foundationData.dataArenaAddress),
                foundationData.dataArenaSize, translatedMemory);
        }
        const auto textInputData = detail::win32TextInputSourcesRuntimeData();
        if (textInputData.address != 0 && textInputData.size != 0) {
            appendReadOnlyHostRegion(
                reinterpret_cast<const void*>(textInputData.address),
                textInputData.size, translatedMemory);
        }
        const auto imageIOData = detail::win32ImageIORuntimeData();
        if (imageIOData.address != 0 && imageIOData.size != 0) {
            appendReadOnlyHostRegion(
                reinterpret_cast<const void*>(imageIOData.address),
                imageIOData.size, translatedMemory);
        }
        const auto cfNetworkData = detail::win32CFNetworkRuntimeData();
        if (cfNetworkData.address != 0 && cfNetworkData.size != 0) {
            appendReadOnlyHostRegion(
                reinterpret_cast<const void*>(cfNetworkData.address),
                cfNetworkData.size, translatedMemory);
        }
        const auto coreTextData = detail::win32CoreTextRuntimeData();
        if (coreTextData.address != 0 && coreTextData.size != 0) {
            appendReadOnlyHostRegion(
                reinterpret_cast<const void*>(coreTextData.address),
                coreTextData.size, translatedMemory);
        }
        const auto securityData = detail::win32SecurityRuntimeData();
        if (securityData.address != 0 && securityData.size != 0) {
            appendReadOnlyHostRegion(
                reinterpret_cast<const void*>(securityData.address),
                securityData.size, translatedMemory);
        }
        const auto utiData = detail::win32UniformTypeIdentifiersRuntimeData();
        if (utiData.address != 0 && utiData.size != 0) {
            appendReadOnlyHostRegion(
                reinterpret_cast<const void*>(utiData.address),
                utiData.size, translatedMemory);
        }
        const auto ioKitData = detail::win32IOKitProviderData();
        if (ioKitData.address != 0 && ioKitData.size != 0) {
            appendReadWriteHostRegion(reinterpret_cast<void*>(ioKitData.address),
                                      ioKitData.size, translatedMemory);
        }
        const auto appleSupportData =
            detail::win32AppleFrameworkSupportRuntimeData();
        if (appleSupportData.address != 0 && appleSupportData.size != 0) {
            appendReadWriteHostRegion(
                reinterpret_cast<void*>(appleSupportData.address),
                appleSupportData.size, translatedMemory);
        }
        const auto quartzCoreData = detail::win32QuartzCoreRuntimeData();
        if (quartzCoreData.address != 0 && quartzCoreData.size != 0) {
            appendReadWriteHostRegion(
                reinterpret_cast<void*>(quartzCoreData.address),
                quartzCoreData.size, translatedMemory);
        }
        if (win32SystemProviderState != nullptr) {
            const auto data = detail::win32LibSystemProviderData(win32SystemProviderState);
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(data.stackGuardAddress),
                                     sizeof(uint64_t), translatedMemory);
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(data.stdinPointerAddress),
                                     sizeof(uint64_t), translatedMemory);
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(data.stdoutPointerAddress),
                                     sizeof(uint64_t), translatedMemory);
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(data.stderrPointerAddress),
                                     sizeof(uint64_t), translatedMemory);
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(data.returnArenaAddress),
                                     data.returnArenaSize, translatedMemory);
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(data.loaderErrorAddress),
                                     data.loaderErrorSize, translatedMemory);
            appendReadOnlyHostRegion(reinterpret_cast<const void*>(data.runeLocaleAddress),
                                     data.runeLocaleSize, translatedMemory);
            if (data.timezoneDataAddress != 0 && data.timezoneDataSize != 0) {
                appendReadWriteHostRegion(reinterpret_cast<void*>(data.timezoneDataAddress),
                                          data.timezoneDataSize, translatedMemory);
            }
            if (data.mbCurMaxAddress != 0 && data.mbCurMaxSize != 0) {
                appendReadOnlyHostRegion(reinterpret_cast<const void*>(data.mbCurMaxAddress),
                                         data.mbCurMaxSize, translatedMemory);
            }
            if (data.machTaskSelfAddress != 0 && data.machTaskSelfSize != 0) {
                appendReadOnlyHostRegion(reinterpret_cast<const void*>(data.machTaskSelfAddress),
                                         data.machTaskSelfSize, translatedMemory);
            }
            if (data.dispatchMainQueueAddress != 0 && data.dispatchMainQueueSize != 0) {
                appendReadOnlyHostRegion(
                    reinterpret_cast<const void*>(data.dispatchMainQueueAddress),
                    data.dispatchMainQueueSize, translatedMemory);
            }
            if (data.environAddress != 0 && data.environSize != 0) {
                appendReadWriteHostRegion(
                    reinterpret_cast<void*>(data.environAddress),
                    data.environSize, translatedMemory);
            }
            if (data.prognameAddress != 0 && data.prognameSize != 0) {
                appendReadWriteHostRegion(
                    reinterpret_cast<void*>(data.prognameAddress),
                    data.prognameSize, translatedMemory);
            }
            if (data.errnoAddress != 0 && data.errnoSize != 0) {
                appendReadWriteHostRegion(
                    reinterpret_cast<void*>(data.errnoAddress),
                    data.errnoSize, translatedMemory);
            }
            if (data.resolverStateAddress != 0 && data.resolverStateSize != 0) {
                appendReadWriteHostRegion(
                    reinterpret_cast<void*>(data.resolverStateAddress),
                    data.resolverStateSize, translatedMemory);
            }
            if (data.vmPageSizeAddress != 0 && data.vmPageSizeSize != 0) {
                appendReadOnlyHostRegion(
                    reinterpret_cast<const void*>(data.vmPageSizeAddress),
                    data.vmPageSizeSize, translatedMemory);
            }
            if (data.heapAddress != 0 && data.heapSize != 0) {
                translatedMemory.push_back({
                    data.heapAddress, reinterpret_cast<uint8_t*>(data.heapAddress),
                    data.heapSize, exec::GuestMemoryAccess::Read |
                                   exec::GuestMemoryAccess::Write});
            }
        }
#endif

        appendReadWriteHostRegion(argumentPointers.data(),
                                  argumentPointers.size() * sizeof(char*), translatedMemory);
        appendReadWriteHostRegion(initializerArgumentPointers.data(),
                                  initializerArgumentPointers.size() * sizeof(const char*),
                                  translatedMemory);
        appendReadWriteHostRegion(environmentEntries.data(),
                                  environmentEntries.size() * sizeof(const char*),
                                  translatedMemory);
        appendReadWriteHostRegion(mainEnvironmentPointers.data(),
                                  mainEnvironmentPointers.size() * sizeof(char*),
                                  translatedMemory);
        appendReadOnlyHostRegion(appleValues, sizeof(appleValues), translatedMemory);
        appendReadWriteHostRegion(&initializerArgumentCount,
                                  sizeof(initializerArgumentCount), translatedMemory);
        appendReadWriteHostRegion(&initializerArguments,
                                  sizeof(initializerArguments), translatedMemory);
        appendReadWriteHostRegion(&initializerEnvironment,
                                  sizeof(initializerEnvironment), translatedMemory);
        appendReadWriteHostRegion(&programNamePointer,
                                  sizeof(programNamePointer), translatedMemory);
        appendReadWriteHostRegion(&programVariables, sizeof(programVariables), translatedMemory);
        for (auto& argument : ownedArguments) {
            appendMutableCString(argument.data(), translatedMemory);
        }
        for (const char* entry : environmentEntries) {
            if (entry != nullptr) {
                appendMutableCString(const_cast<char*>(entry), translatedMemory);
            }
        }
        appendMutableCString(programName.data(), translatedMemory);
        appendMutableCString(executableApple.data(), translatedMemory);
    }

    size_t initializerCount = 0;
    size_t terminatorCount = 0;
#if defined(_WIN32)
    detail::DynamicGuestExecutionState dynamicGuestState;
    if (translatedExecutor != nullptr && win32SystemProviderState != nullptr) {
        status = initializeDynamicGuestState(
            prepared, executionCapabilities, translatedBridge.get(),
            win32SystemProviderState, dynamicGuestState);
        if (!status) return status;
        dynamicGuestState.persistentMemory = &translatedMemory;
        dynamicGuestState.registerUnwind = [&](const loader::MappedImage& image) {
            bool registered = false;
            auto result = registerGuestUnwindInfo(image, registered);
            if (result && registered) ++unwindImageCount;
            return result;
        };
        dynamicGuestState.notifyImageAdded = [&](const loader::MappedImage& image) {
            return detail::notifyWin32LibSystemImageAdded(
                win32SystemProviderState, image.loadAddress(),
                static_cast<uint64_t>(image.slide()));
        };
        dynamicGuestState.runInitializers = [&](
            const loader::MappedImage& image, std::string_view identity) {
            size_t count = 0;
            auto result = runInitializers(
                image, identity, initializerContext, translatedExecutor.get(),
                &translatedMemory, translatedStackPointer, translatedBridge.get(), count);
            if (result) initializerCount += count;
            return result;
        };
        dynamicGuestState.registerTerminators = [&](const loader::MappedImage& image) {
            size_t count = 0;
            auto result = registerTerminators(image, &translatedTerminators, count);
            if (result) terminatorCount += count;
            return result;
        };
        const auto visitLoadedImage = [&](uint64_t address, auto&& visitor) -> bool {
            std::lock_guard lock(dynamicGuestState.mutex);
            if (prepared.image.offsetForRuntimeAddress(address).has_value()) {
                return visitor(prepared.image, prepared.plan.application.executablePath);
            }
            for (const auto& guest : prepared.guestImages) {
                if (guest.image.offsetForRuntimeAddress(address).has_value()) {
                    return visitor(guest.image, guest.plan.path);
                }
            }
            for (const auto& guest : dynamicGuestState.images) {
                if (guest.image.offsetForRuntimeAddress(address).has_value()) {
                    return visitor(guest.image, guest.plan.path);
                }
            }
            return false;
        };

        detail::Win32GuestDynamicLoader dynamicLoader;
        dynamicLoader.open = [this, &dynamicGuestState](
            exec::AArch64GuestServiceCallFrame& frame, uint64_t callerAddress,
            std::string_view path, uint64_t mode, uint64_t& handle) {
            return faultInDynamicGuestImage(
                dynamicGuestState, frame, callerAddress, path, mode, handle);
        };
        dynamicLoader.symbol = [this, &dynamicGuestState](
            exec::AArch64GuestServiceCallFrame& frame, uint64_t handle,
            std::string_view symbol, uint64_t& address) {
            return resolveDynamicGuestSymbol(dynamicGuestState, frame, handle, symbol, address);
        };
        dynamicLoader.close = [this, &dynamicGuestState](uint64_t handle) {
            return closeDynamicGuestImage(dynamicGuestState, handle);
        };
        dynamicLoader.execute = [this, &dynamicGuestState](
            exec::AArch64GuestServiceCallFrame& frame, uint64_t callerAddress,
            std::string_view path, uint64_t& entryPoint) {
            uint64_t handle = 0;
            auto status = faultInDynamicGuestImage(
                dynamicGuestState, frame, callerAddress, path, 0, handle,
                true, &entryPoint);
            if (status) emitInitializationTrace("exec-handoff", path);
            return status;
        };
        dynamicLoader.unwindSections = [visitLoadedImage](
            uint64_t address, detail::Win32GuestUnwindSections& out) {
            return visitLoadedImage(address, [&](const loader::MappedImage& image,
                                                  const std::string&) {
                out.machHeader = image.loadAddress();
                for (const auto& segment : image.info().segments) {
                    for (const auto& section : segment.sections) {
                        if (section.name != "__eh_frame" && section.name != "__unwind_info") continue;
                        const auto runtimeAddress =
                            image.runtimeAddressForVMAddress(section.virtualAddress);
                        if (!runtimeAddress.has_value()) continue;
                        if (section.name == "__eh_frame") {
                            out.dwarfSection = *runtimeAddress;
                            out.dwarfSectionLength = section.size;
                        } else {
                            out.compactUnwindSection = *runtimeAddress;
                            out.compactUnwindSectionLength = section.size;
                        }
                    }
                }
                return true;
            });
        };
        dynamicLoader.atExit = [&translatedTerminators, &dynamicGuestState, visitLoadedImage](
            uint64_t function, uint64_t argument, uint64_t dso) {
            std::lock_guard lock(dynamicGuestState.mutex);
            if (function == 0) {
                return core::Status::error(core::StatusCode::InvalidArgument,
                                           "__cxa_atexit function is null");
            }
            const bool executable = visitLoadedImage(function, [function](const loader::MappedImage& image,
                                                                   const std::string&) {
                return std::any_of(image.info().segments.begin(), image.info().segments.end(),
                    [&image, function](const auto& segment) {
                        if ((segment.initialProtection & 0x4) == 0) return false;
                        const auto start = image.runtimeAddressForVMAddress(segment.virtualAddress);
                        return start.has_value() && function >= *start &&
                               function - *start < segment.virtualSize;
                    });
            });
            if (!executable) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "__cxa_atexit function is outside executable guest memory");
            }
            translatedTerminators.push_back({function, argument, dso});
            return core::Status::ok();
        };
        // Nested provider callbacks (std::call_once, dispatch_sync_f, ...)
        // run on their own GuestStack. Deeper callbacks can receive pointers
        // into any caller's stack, so every snapshot must include all active
        // nested stacks on this thread in addition to translatedMemory.
        auto invokeTranslatedGuestCallback =
            [&translatedMemory, &translatedBridge, &dynamicGuestState](
                uint64_t function, const std::array<uint64_t, 8>& arguments,
                size_t argumentCount, size_t requestedStackSize,
                uint64_t& result,
                const std::array<exec::AArch64GuestVector, 8>* vectors,
                size_t vectorCount) {
            if (function == 0 || translatedBridge == nullptr) {
                return core::Status::error(core::StatusCode::InvalidArgument,
                                           "pthread guest start routine is unavailable");
            }
            std::unique_ptr<exec::AArch64GuestExecutor> executor;
            auto& executorPool = nestedGuestExecutorPool();
            if (!executorPool.empty()) {
                executor = std::move(executorPool.back());
                executorPool.pop_back();
            } else {
                executor = exec::makeDynarmicAArch64GuestExecutor();
            }
            if (executor == nullptr) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "pthread has no ARM64 DBT executor");
            }
            struct NestedExecutorPoolGuard {
                std::unique_ptr<exec::AArch64GuestExecutor>& executor;
                ~NestedExecutorPoolGuard() {
                    if (executor != nullptr) {
                        nestedGuestExecutorPool().push_back(
                            std::move(executor));
                    }
                }
            } executorPoolGuard{executor};
            const size_t stackBytes = requestedStackSize == 0
                ? detail::kDefaultPThreadStackBytes : requestedStackSize;
            if (stackBytes > detail::kMaximumPThreadStackBytes) {
                return core::Status::error(core::StatusCode::Unsupported,
                                           "pthread guest stack request is too large");
            }
            // Reuse the host-backed guest stack per active nesting depth.
            // Provider callbacks invoke guest blocks extremely frequently
            // during plug-in registration; mapping a fresh guarded stack with
            // VirtualAlloc/VirtualFree for each call dominated runtime.
            auto& activeNestedGuestStacks = activeNestedGuestStacksRef();
            const size_t stackDepth = activeNestedGuestStacks.size();
            auto& stackPool = nestedGuestStackPool();
            auto& stackSizes = nestedGuestStackSizes();
            if (stackPool.size() <= stackDepth) {
                stackPool.resize(stackDepth + 1);
            }
            if (stackSizes.size() <= stackDepth) {
                stackSizes.resize(stackDepth + 1, 0);
            }
            if (stackPool[stackDepth] == nullptr ||
                stackSizes[stackDepth] != stackBytes) {
                auto allocated = std::make_unique<exec::GuestStack>();
                auto status = exec::GuestStack::allocate(stackBytes, *allocated);
                if (!status) return status;
                stackPool[stackDepth] = std::move(allocated);
                stackSizes[stackDepth] = stackBytes;
            }
            exec::GuestStack& stack = *stackPool[stackDepth];
            stack.reset();
            auto status = stack.alignCursor(16U);
            if (!status) return status;
            const exec::AArch64GuestMemoryRegion stackRegion{
                reinterpret_cast<uint64_t>(stack.usableBegin()), stack.usableBegin(),
                static_cast<size_t>(stack.usableEnd() - stack.usableBegin()),
                exec::GuestMemoryAccess::Read | exec::GuestMemoryAccess::Write};
            std::vector<exec::AArch64GuestMemoryRegion> memory;
            try {
                {
                    std::lock_guard lock(dynamicGuestState.mutex);
                    memory = translatedMemory;
                }
                memory.reserve(memory.size() +
                               activeNestedGuestStacks.size() + 1);
                memory.insert(memory.end(), activeNestedGuestStacks.begin(),
                              activeNestedGuestStacks.end());
                memory.push_back(stackRegion);
            } catch (const std::bad_alloc&) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "pthread guest memory snapshot exhausted host memory");
            }
            activeNestedGuestStacks.push_back(stackRegion);
            struct ActiveNestedStackGuard {
                ~ActiveNestedStackGuard() {
                    auto& stacks = activeNestedGuestStacksRef();
                    if (!stacks.empty()) stacks.pop_back();
                }
            } activeStackGuard{};
            return invokeTranslatedGuest(
                *executor, function, arguments, argumentCount,
                reinterpret_cast<uint64_t>(stack.cursor()), memory, result,
                translatedBridge.get(), vectors, vectorCount);
        };
        dynamicLoader.invokeGuest = [invokeTranslatedGuestCallback](
            uint64_t function, uint64_t argument, size_t requestedStackSize,
            uint64_t& result) {
            std::array<uint64_t, 8> args{};
            args[0] = argument;
            return invokeTranslatedGuestCallback(
                function, args, 1, requestedStackSize, result, nullptr, 0);
        };
        dynamicLoader.invokeGuestArgs = [invokeTranslatedGuestCallback](
            uint64_t function, const std::array<uint64_t, 8>& arguments,
            size_t argumentCount, size_t requestedStackSize, uint64_t& result) {
            return invokeTranslatedGuestCallback(
                function, arguments, argumentCount, requestedStackSize, result,
                nullptr, 0);
        };
        detail::win32FoundationSetGuestFunctionCallback(
            [invokeTranslatedGuestCallback](
                uint64_t function, const std::array<uint64_t, 8>& arguments,
                size_t argumentCount, uint64_t& result) {
                return invokeTranslatedGuestCallback(
                    function, arguments, argumentCount, 0, result, nullptr, 0);
            });
        appKit_.setGuestFunctionInvoker(
            [invokeTranslatedGuestCallback](
                uint64_t function, const std::array<uint64_t, 8>& arguments,
                size_t argumentCount, uint64_t& result) {
                return invokeTranslatedGuestCallback(
                    function, arguments, argumentCount, 0, result, nullptr, 0);
            });
        appKit_.setGuestFunctionVectorInvoker(
            [invokeTranslatedGuestCallback](
                uint64_t function, const std::array<uint64_t, 8>& arguments,
                size_t argumentCount,
                const std::array<std::array<uint64_t, 2>, 8>& vectorArguments,
                size_t vectorArgumentCount, uint64_t& result) {
                std::array<exec::AArch64GuestVector, 8> vectors{};
                for (size_t index = 0; index < vectorArguments.size(); ++index) {
                    vectors[index] = vectorArguments[index];
                }
                return invokeTranslatedGuestCallback(
                    function, arguments, argumentCount, 0, result, &vectors,
                    vectorArgumentCount);
            });
        dynamicLoader.imageCount = [&prepared, &dynamicGuestState]() -> size_t {
            std::lock_guard lock(dynamicGuestState.mutex);
            return 1 + prepared.guestImages.size() + dynamicGuestState.images.size();
        };
        dynamicLoader.imageHeader = [&prepared, &dynamicGuestState](
            size_t index) -> uint64_t {
            std::lock_guard lock(dynamicGuestState.mutex);
            if (index == 0) return prepared.image.loadAddress();
            size_t offset = index - 1;
            if (offset < prepared.guestImages.size())
                return prepared.guestImages[offset].image.loadAddress();
            offset -= prepared.guestImages.size();
            if (offset < dynamicGuestState.images.size())
                return dynamicGuestState.images[offset].image.loadAddress();
            return 0;
        };
        dynamicLoader.imageSlide = [&prepared, &dynamicGuestState](
            size_t index) -> uint64_t {
            std::lock_guard lock(dynamicGuestState.mutex);
            if (index == 0) return static_cast<uint64_t>(prepared.image.slide());
            size_t offset = index - 1;
            if (offset < prepared.guestImages.size())
                return static_cast<uint64_t>(prepared.guestImages[offset].image.slide());
            offset -= prepared.guestImages.size();
            if (offset < dynamicGuestState.images.size())
                return static_cast<uint64_t>(dynamicGuestState.images[offset].image.slide());
            return 0;
        };
        dynamicLoader.imagePath = [&prepared, &dynamicGuestState](
            size_t index, std::string& path) -> bool {
            std::lock_guard lock(dynamicGuestState.mutex);
            if (index == 0) {
                path = prepared.plan.application.executablePath;
                return true;
            }
            size_t offset = index - 1;
            if (offset < prepared.guestImages.size()) {
                path = prepared.guestImages[offset].plan.path;
                return true;
            }
            offset -= prepared.guestImages.size();
            if (offset < dynamicGuestState.images.size()) {
                path = dynamicGuestState.images[offset].plan.path;
                return true;
            }
            return false;
        };
        dynamicLoader.imageHeaderForHandle = [&dynamicGuestState](
            uint64_t handle) -> uint64_t {
            std::lock_guard lock(dynamicGuestState.mutex);
            const auto found = dynamicGuestState.pathsByHandle.find(handle);
            if (found == dynamicGuestState.pathsByHandle.end()) return 0;
            for (const auto& guest : dynamicGuestState.images) {
                if (guest.plan.path == found->second) return guest.image.loadAddress();
            }
            return 0;
        };
        dynamicLoader.addressInfo = [visitLoadedImage](
            uint64_t address, detail::Win32GuestAddressInfo& out) {
            return visitLoadedImage(address, [&](const loader::MappedImage& image,
                                                  const std::string& path) {
                out.imagePath = path;
                out.imageBase = image.loadAddress();
                uint64_t nearest = 0;
                for (const auto& symbol : image.info().exports) {
                    if (symbol.isReexport()) continue;
                    const uint64_t candidate = symbol.isAbsolute()
                        ? symbol.imageOffset
                        : image.loadAddress() + symbol.imageOffset;
                    if (candidate > address || candidate < nearest) continue;
                    nearest = candidate;
                    out.symbolName = symbol.name;
                    out.symbolAddress = candidate;
                }
                return true;
            });
        };
        status = detail::configureWin32LibSystemDynamicLoader(
            win32SystemProviderState, std::move(dynamicLoader));
        if (!status) return status;
    }
#endif
    auto* translatedMemoryPointer = translatedExecutor != nullptr ? &translatedMemory : nullptr;
    const auto snapshotTranslatedMemory = [&](
        std::vector<exec::AArch64GuestMemoryRegion>& snapshot) -> core::Status {
        try {
#if defined(_WIN32)
            if (translatedExecutor != nullptr && win32SystemProviderState != nullptr) {
                std::lock_guard lock(dynamicGuestState.mutex);
                snapshot = translatedMemory;
                return core::Status::ok();
            }
#endif
            snapshot = translatedMemory;
            return core::Status::ok();
        } catch (const std::bad_alloc&) {
            snapshot.clear();
            return core::Status::error(
                core::StatusCode::ResourceExhausted,
                "translated guest memory snapshot exhausted host memory");
        }
    };

    emitInitializationTrace("initializers-enter", "@closure");
    for (const auto& guest : prepared.guestImages) {
        std::vector<exec::AArch64GuestMemoryRegion> initializerMemory;
        auto* initializerMemoryPointer = translatedMemoryPointer;
        if (translatedExecutor != nullptr) {
            status = snapshotTranslatedMemory(initializerMemory);
            if (!status) return status;
            initializerMemoryPointer = &initializerMemory;
        }
        size_t guestInitializerCount = 0;
        status = runInitializers(
            guest.image, guest.plan.path, initializerContext, translatedExecutor.get(),
            initializerMemoryPointer, translatedStackPointer, translatedBridge.get(),
            guestInitializerCount);
        if (!status) return status;
        initializerCount += guestInitializerCount;
        size_t guestTerminatorCount = 0;
#if defined(_WIN32)
        std::unique_lock<std::recursive_mutex> guestTerminatorLock;
        if (translatedExecutor != nullptr && win32SystemProviderState != nullptr)
            guestTerminatorLock = std::unique_lock(dynamicGuestState.mutex);
#endif
        status = registerTerminators(
            guest.image, translatedExecutor != nullptr ? &translatedTerminators : nullptr,
            guestTerminatorCount);
        if (!status) return status;
        terminatorCount += guestTerminatorCount;
    }
    std::vector<exec::AArch64GuestMemoryRegion> mainInitializerMemory;
    auto* mainInitializerMemoryPointer = translatedMemoryPointer;
    if (translatedExecutor != nullptr) {
        status = snapshotTranslatedMemory(mainInitializerMemory);
        if (!status) return status;
        mainInitializerMemoryPointer = &mainInitializerMemory;
    }
    size_t mainInitializerCount = 0;
    status = runInitializers(
        prepared.image, "@main", initializerContext, translatedExecutor.get(),
        mainInitializerMemoryPointer, translatedStackPointer, translatedBridge.get(),
        mainInitializerCount);
    if (!status) return status;
    initializerCount += mainInitializerCount;
    emitInitializationTrace("initializers-complete", "@closure", {}, {}, initializerCount);
    size_t mainTerminatorCount = 0;
    {
#if defined(_WIN32)
        std::unique_lock<std::recursive_mutex> mainTerminatorLock;
        if (translatedExecutor != nullptr && win32SystemProviderState != nullptr)
            mainTerminatorLock = std::unique_lock(dynamicGuestState.mutex);
#endif
        status = registerTerminators(
            prepared.image, translatedExecutor != nullptr ? &translatedTerminators : nullptr,
            mainTerminatorCount);
    }
    if (!status) return status;
    terminatorCount += mainTerminatorCount;

    int exitCode = 0;
    if (invokeMain) {
        emitInitializationTrace("guest-main", "@main");
        if (translatedExecutor != nullptr) {
            std::array<uint64_t, 8> mainArguments{};
            mainArguments[0] = static_cast<uint64_t>(ownedArguments.size());
            mainArguments[1] = reinterpret_cast<uint64_t>(argumentPointers.data());
            mainArguments[2] = reinterpret_cast<uint64_t>(mainEnvironmentPointers.data());
            mainArguments[3] = reinterpret_cast<uint64_t>(appleValues);
            std::vector<exec::AArch64GuestMemoryRegion> mainMemory;
            status = snapshotTranslatedMemory(mainMemory);
            if (!status) return status;
            uint64_t returnValue = 0;
            status = invokeTranslatedGuest(
                *translatedExecutor, *prepared.image.entryPointAddress(), mainArguments, 4,
                translatedStackPointer, mainMemory, returnValue,
                translatedBridge.get());
            if (!status) return status;
            exitCode = static_cast<int>(static_cast<int32_t>(
                static_cast<uint32_t>(returnValue)));
        } else {
            using MainFunction = int (*)(int, char**, char**, const char* const*);
            const auto mainFunction =
                reinterpret_cast<MainFunction>(*prepared.image.entryPointAddress());
            exitCode = mainFunction(
                static_cast<int>(ownedArguments.size()), argumentPointers.data(),
                mainEnvironmentPointers.data(), appleValues);
        }
        emitInitializationTrace("main-return", "@main");

        if (translatedExecutor != nullptr) {
            std::vector<TranslatedTerminator> terminatorsToRun;
            std::vector<exec::AArch64GuestMemoryRegion> terminationMemory;
            try {
#if defined(_WIN32)
                if (win32SystemProviderState != nullptr) {
                    std::lock_guard lock(dynamicGuestState.mutex);
                    terminatorsToRun = translatedTerminators;
                    terminationMemory = translatedMemory;
                } else
#endif
                {
                    terminatorsToRun = translatedTerminators;
                    terminationMemory = translatedMemory;
                }
            } catch (const std::bad_alloc&) {
                return core::Status::error(
                    core::StatusCode::ResourceExhausted,
                    "guest termination snapshot exhausted host memory");
            }
            for (auto it = terminatorsToRun.rbegin();
                 it != terminatorsToRun.rend(); ++it) {
                std::array<uint64_t, 8> terminatorArguments{};
                terminatorArguments[0] = it->argument;
                uint64_t ignored = 0;
                status = invokeTranslatedGuest(
                    *translatedExecutor, it->function, terminatorArguments, 1,
                    translatedStackPointer, terminationMemory, ignored,
                    translatedBridge.get());
                if (!status) return status;
            }
        }
    } else {
        emitInitializationTrace("probe-complete", "@main");
    }
    ExecutionResult result;
    result.plan = std::move(prepared.plan);
    result.fixupCount = prepared.fixups.fixups.size();
    result.initializerCount = initializerCount;
    result.terminatorCount = terminatorCount;
    result.threadLocalImageCount = prepared.threadLocalImageCount;
    result.unwindImageCount = unwindImageCount;
    result.selectorCount = prepared.objectiveC.selectorsRegistered;
    result.objectiveCClassCount = prepared.objectiveC.classesRegistered;
    result.objectiveCCategoryCount = prepared.objectiveC.categoriesRegistered;
    result.objectiveCProtocolCount = prepared.objectiveC.protocolsRegistered;
    result.objectiveCProtocolMethodCount = prepared.objectiveC.protocolMethodsRegistered;
    result.objectiveCMethodCount = prepared.objectiveC.methodsRegistered;
    result.objectiveCIvarCount = prepared.objectiveC.ivarsRegistered;
    result.objectiveCLoadMethodCount = prepared.objectiveC.loadMethodsInvoked;
    result.guestImageCount = prepared.guestImages.size();
    for (const auto& guest : prepared.guestImages) {
        result.fixupCount += guest.fixups.fixups.size();
        result.selectorCount += guest.objectiveC.selectorsRegistered;
        result.objectiveCClassCount += guest.objectiveC.classesRegistered;
        result.objectiveCCategoryCount += guest.objectiveC.categoriesRegistered;
        result.objectiveCProtocolCount += guest.objectiveC.protocolsRegistered;
        result.objectiveCProtocolMethodCount +=
            guest.objectiveC.protocolMethodsRegistered;
        result.objectiveCMethodCount += guest.objectiveC.methodsRegistered;
        result.objectiveCIvarCount += guest.objectiveC.ivarsRegistered;
        result.objectiveCLoadMethodCount += guest.objectiveC.loadMethodsInvoked;
    }
    result.imageRetainedForProcessLifetime = true;
    result.exitCode = exitCode;
    out = std::move(result);
    return core::Status::ok();
}

void ApplicationRuntime::addRoute(const std::string& installName, routing::Route route) {
    router_.addRoute(installName, std::move(route));
}

void ApplicationRuntime::registerCompatibilitySymbol(std::string_view symbolName,
                                                     uint64_t address) {
    compatibilitySymbols_[std::string(symbolName)] = address;
}

void ApplicationRuntime::registerCompatibilityDataSymbol(
    std::string_view symbolName, uint64_t address, size_t size,
    exec::GuestMemoryAccess access) {
    if (symbolName.empty() || address == 0 || size == 0) return;
    compatibilityDataSymbols_[std::string(symbolName)] =
        CompatibilityDataSymbol{address, size, access};
}

void ApplicationRuntime::registerCompatibilityHostCall(
    std::string_view symbolName, exec::AArch64HostCallHandler handler) {
    if (symbolName.empty() || !handler) return;
    CompatibilityHostCall call;
    call.abi = exec::darwinBridgeABIForSymbol(symbolName);
    call.legacyGprOnly = true;
    call.handler = [handler = std::move(handler)](
                       exec::AArch64GuestServiceCallFrame& frame) mutable {
        return handler(frame.generalPurpose);
    };
    compatibilityHostCalls_[std::string(symbolName)] = std::move(call);
}

void ApplicationRuntime::registerCompatibilityHostCall(
    std::string_view symbolName, const exec::TranslatedBridgeABI& abi,
    exec::AArch64TypedHostCallHandler handler, uint64_t nativeAddress) {
    if (symbolName.empty() || !handler || !exec::validTranslatedBridgeABI(abi)) return;
    compatibilityHostCalls_[std::string(symbolName)] =
        CompatibilityHostCall{abi, std::move(handler), nativeAddress, false};
}

}  // namespace mosaic::runtime
