#pragma once

#include <memory>
#include <optional>
#include <string>
#include <unordered_set>

#include <AOT32ExternalRuntime.h>
#include <AOT32MemoryArena.h>
#include <Dyld32ImageSetLoader.h>
#include <Dyld32PlatformImports.h>
#include <Legacy32GuestHeap.h>
#include <Legacy32GuestStdio.h>
#include <ObjC32ABICatalog.h>
#include <ObjC32HostRuntime.h>
#include <ObjC32ProxyRegistry.h>

namespace mosaic::legacy32 {

class Darwin32SyscallDispatcher;

core::Status buildLegacy32ObjCCatalog(const GuestAddressSpace& memory,
                                      const Dyld32LoadedImageSet& images,
                                      ObjC32ABICatalog& catalog);

class Legacy32PlatformRuntime final : public AOT32ExternalRuntime {
public:
    Legacy32PlatformRuntime(const Dyld32PlatformImportRegistry& imports,
                            AOT32MemoryArena& memory,
                            std::unique_ptr<ObjC32HostRuntime> objcRuntime,
                            ObjC32ABICatalog objcCatalog = {},
                            Darwin32SyscallDispatcher* files = nullptr);

    bool ownsTarget(uint32_t guestAddress) const override;
    core::Status initializePlatformData();
    core::Status invoke(uint32_t guestAddress, Arm32State& state) override;
    bool consumeGuestTransfer(AOT32GuestTransfer& transfer) override;

    [[nodiscard]] size_t proxyCount() const { return proxies_.size(); }
    [[nodiscard]] uint32_t guestUncaughtExceptionHandler() const {
        return guestUncaughtExceptionHandler_;
    }

private:
    core::Status invokeObjectiveC(std::string_view symbol, Arm32State& state);
    core::Status invokeFoundation(std::string_view symbol, Arm32State& state);
    core::Status invokeUIKit(std::string_view symbol, Arm32State& state);
    core::Status invokeRuntimeContinuation(uint32_t guestAddress, Arm32State& state);
    core::Status invokeMessageSend(bool structureReturn, Arm32State& state);
    core::Status invokeLibSystem(std::string_view symbol, Arm32State& state);

    core::Status resolveReceiver(uint32_t guestValue, uintptr_t& hostValue,
                                 ObjC32ProxyKind& kind);
    core::Status resolveSelectorName(uint32_t guestValue, std::string& name);
    core::Status guestStringValue(uint32_t guestValue, std::string& value);
    core::Status formatGuestVariadic(std::string_view format, Arm32State& state,
                                     uint32_t firstWord, bool allowObjectiveCObjects,
                                     std::string& output);
    core::Status invokeNSStringFormat(Arm32State& state);
    core::Status proxyForHost(uintptr_t hostValue, ObjC32ProxyKind kind,
                              uint32_t& guestValue);
    core::Status ensurePlatformDataPage(uint32_t guestAddress);

    const Dyld32PlatformImportRegistry& imports_;
    AOT32MemoryArena& memory_;
    std::unique_ptr<ObjC32HostRuntime> objcRuntime_;
    ObjC32ABICatalog objcCatalog_;
    ObjC32ProxyRegistry proxies_;
    Legacy32GuestHeap heap_;
    std::unique_ptr<Legacy32GuestStdio> stdio_;
    uint32_t nextProxy_ = 0xf8000000U;
    std::optional<AOT32GuestTransfer> pendingGuestTransfer_;
    uint32_t guestUncaughtExceptionHandler_ = 0;
    std::unordered_set<uint32_t> sjljFrames_;
    std::unordered_set<uint32_t> platformDataPages_;
    uint32_t uiApplicationReturnAddress_ = 0;
    uint32_t uiDelegateClass_ = 0;
    uint32_t uiDelegateObject_ = 0;
    uint8_t uiLifecycleStage_ = 0;
};

}  // namespace mosaic::legacy32
