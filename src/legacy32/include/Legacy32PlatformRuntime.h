#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <AOT32ExternalRuntime.h>
#include <AOT32MemoryArena.h>
#include <CAbi32Catalog.h>
#include <CAbi32RecipeRuntime.h>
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
  Legacy32PlatformRuntime(const Dyld32PlatformImportRegistry& imports, AOT32MemoryArena& memory,
                          std::unique_ptr<ObjC32HostRuntime> objcRuntime,
                          ObjC32ABICatalog objcCatalog = {},
                          Darwin32SyscallDispatcher* files = nullptr,
                          CAbi32Catalog cAbiCatalog = {});

  bool ownsTarget(uint32_t guestAddress) const override;
  core::Status initializePlatformData();
  core::Status invoke(uint32_t guestAddress, Arm32State& state) override;
  bool consumeGuestTransfer(AOT32GuestTransfer& transfer) override;
  bool consumeProcessExit(AOT32ProcessExit& processExit) override;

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
    core::Status invokeMessageSendSuper2(Arm32State& state);
    core::Status invokeLibSystem(std::string_view symbol, Arm32State& state);

    core::Status resolveReceiver(uint32_t guestValue, uintptr_t& hostValue,
                                 ObjC32ProxyKind& kind);
    core::Status resolveSelectorName(uint32_t guestValue, std::string& name);
    core::Status guestStringValue(uint32_t guestValue, std::string& value);
    core::Status formatGuestVariadic(std::string_view format, Arm32State& state,
                                     uint32_t firstWord, bool allowObjectiveCObjects,
                                     std::string& output);
    core::Status invokeNSStringFormat(Arm32State& state);
    core::Status invokeNSStringAppendFormat(uintptr_t hostReceiver, Arm32State& state);
    core::Status proxyForHost(uintptr_t hostValue, ObjC32ProxyKind kind,
                              uint32_t& guestValue);
    core::Status ensurePlatformDataPage(uint32_t guestAddress);
    std::optional<ObjC32MethodABI> guestInstanceMethod(uint32_t guestObject,
                                                       std::string_view selector);
    core::Status schedulePendingUIKitLifecycle(Arm32State& state,
                                               bool createContext,
                                               bool& scheduled);

    const Dyld32PlatformImportRegistry& imports_;
    AOT32MemoryArena& memory_;
    std::unique_ptr<ObjC32HostRuntime> objcRuntime_;
    ObjC32ABICatalog objcCatalog_;
    CAbi32Catalog cAbiCatalog_;
    ObjC32ProxyRegistry proxies_;
    Legacy32GuestHeap heap_;
    CAbi32RecipeRuntime cAbiRecipes_;
    std::unique_ptr<Legacy32GuestStdio> stdio_;
    uint32_t nextProxy_ = 0xf8000000U;
    std::optional<AOT32GuestTransfer> pendingGuestTransfer_;
    std::optional<int32_t> pendingProcessExit_;
    uint32_t guestUncaughtExceptionHandler_ = 0;
    std::unordered_set<uint32_t> sjljFrames_;
    std::unordered_set<uint32_t> platformDataPages_;
    // Host NSFastEnumerationState is 8 x 64-bit words on the 64-bit Apple host.
    // Keep it outside guest RAM and mirror only the ARM32-visible state fields.
    std::unordered_map<uint32_t, std::array<uint64_t, 8>> fastEnumerationStates_;
    uint32_t uiApplicationReturnAddress_ = 0;
    uint32_t uiDelegateClass_ = 0;
    uint32_t uiDelegateObject_ = 0;
    uint8_t uiLifecycleStage_ = 0;
    struct DispatchOnceContext {
        uint32_t returnAddress = 0;
        uint32_t predicateAddress = 0;
    };
    std::vector<DispatchOnceContext> dispatchOnceStack_;
    struct DispatchCallbackContext {
        uint32_t returnAddress = 0;
    };
    struct DeferredDispatchBlock {
        uint64_t dueTime = 0;
        uint32_t queue = 0;
        uint32_t block = 0;
    };
    std::vector<DispatchCallbackContext> dispatchCallbackStack_;
    std::vector<DeferredDispatchBlock> deferredDispatchBlocks_;
    uint32_t nextDispatchSemaphoreHandle_ = 0xf0ffd000U;
    std::unordered_map<uint32_t, int64_t> dispatchSemaphores_;
    struct UIKitLifecycleCallbackContext {
        uint32_t returnAddress = 0;
        uint32_t resultR0 = 0;
        uint32_t resultR1 = 0;
    };
    std::vector<UIKitLifecycleCallbackContext> uikitLifecycleCallbackStack_;
};

}  // namespace mosaic::legacy32
