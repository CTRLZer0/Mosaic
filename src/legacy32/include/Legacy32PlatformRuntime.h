#pragma once

#include <array>
#include <deque>
#include <memory>
#include <optional>
#include <span>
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
#include <Legacy32AudioRuntime.h>
#include <Legacy32CxxAbiRuntime.h>
#include <Legacy32CoreGraphicsRuntime.h>
#include <Legacy32GuestStdio.h>
#include <Legacy32LocaleRuntime.h>
#include <Legacy32StdlibRuntime.h>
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
                            CAbi32Catalog cAbiCatalog = {}, std::string guestBundlePath = {},
                            std::string mainStoryboardName = {});
    ~Legacy32PlatformRuntime();

    bool ownsTarget(uint32_t guestAddress) const override;
    core::Status initializePlatformData();
    core::Status invoke(uint32_t guestAddress, Arm32State& state) override;
    bool consumeGuestTransfer(AOT32GuestTransfer& transfer) override;
    bool consumeProcessExit(AOT32ProcessExit& processExit) override;

    // A Mach-O process entry is entered by dyld/the kernel rather than called by
    // a guest function. Give a returning main() a deterministic runtime target
    // so its r0 value becomes the process exit code instead of branching to LR=0.
    void installProcessEntryReturn(Arm32State& state) const noexcept;

    // Runs materialized Mach-O __mod_init_func entries before the saved process entry state.
    // Targets use architectural bit 0 for Thumb, matching dyld function pointers.
    core::Status beginModuleInitializers(Arm32State& state,
                                         std::span<const uint32_t> encodedTargets,
                                         const std::array<uint32_t, 4>& arguments);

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
    core::Status invokeMessageSendSuper2(bool structureReturn, Arm32State& state);
    core::Status invokeLibSystem(std::string_view symbol, Arm32State& state);
    core::Status invokePthreadCreate(Arm32State& state);
    core::Status invokePthreadSetSchedParam(Arm32State& state);
    core::Status invokeScheduledPthread(std::string_view symbol, Arm32State& state, bool& handled);
    core::Status scheduleStdlibComparator(const Legacy32StdlibRuntime::CallbackRequest& request,
                                          Arm32State& state);
    core::Status schedulePendingAudioQueueCallback(Arm32State& state);
    core::Status switchToNextGuestThread(Arm32State& state, bool& switched);
    core::Status finishCurrentGuestThread(Arm32State& state);
    void wakeGuestThreadWaiters(uint32_t mutex);
    core::Status wakeCxxGuardWaiters(uint32_t guardAddress, bool initialized);

    core::Status resolveReceiver(uint32_t guestValue, uintptr_t& hostValue, ObjC32ProxyKind& kind);
    core::Status resolveSelectorName(uint32_t guestValue, std::string& name);
    core::Status guestStringValue(uint32_t guestValue, std::string& value);
    core::Status formatGuestVariadic(std::string_view format, Arm32State& state, uint32_t firstWord,
                                     bool allowObjectiveCObjects, std::string& output);
    core::Status invokeNSStringFormat(Arm32State& state);
    core::Status invokeNSStringAppendFormat(uintptr_t hostReceiver, Arm32State& state);
    core::Status proxyForHost(uintptr_t hostValue, ObjC32ProxyKind kind, uint32_t& guestValue);
    core::Status proxyOpaquePointer(uintptr_t hostValue, uint32_t& guestValue);
    std::optional<uintptr_t> resolveOpaquePointer(uint32_t guestValue) const;
    core::Status ensurePlatformDataPage(uint32_t guestAddress);
    std::optional<ObjC32MethodABI> guestInstanceMethod(uint32_t guestObject,
                                                       std::string_view selector);
    std::optional<ObjC32MethodABI> guestClassMethod(uint32_t guestClass,
                                                    std::string_view selector);
    core::Status beginUIKitLayerOperation(uint32_t guestView, bool display, Arm32State& state,
                                         bool& handled);
    core::Status continueUIKitLayerOperation(Arm32State& state);
    core::Status scheduleUIKitLayerDisplay(Arm32State& state);
    core::Status presentGuestLayerContents(uint32_t guestLayer, uint32_t guestImage);
    core::Status schedulePendingUIKitLifecycle(Arm32State& state, bool createContext,
                                               bool& scheduled);
    core::Status schedulePendingUIKitBlock(Arm32State& state, bool createContext,
                                           bool& scheduled);
    core::Status schedulePendingUIKitTableReload(Arm32State& state, bool createContext,
                                                 bool& scheduled);
    core::Status scheduleUIKitTableCallback(Arm32State& state);
    core::Status beginUIKitStoryboardBootstrap(Arm32State& state, bool& scheduled);
    core::Status scheduleUIKitStoryboardCall(Arm32State& state);
    core::Status continueUIKitStoryboardBootstrap(Arm32State& state);
    core::Status scheduleUIApplicationLaunch(Arm32State& state);
    core::Status runUIKitMainLoopSlice(Arm32State& state);
    core::Status scheduleDueDeferredObjCCallback(Arm32State& state, bool& scheduled);

    const Dyld32PlatformImportRegistry& imports_;
    AOT32MemoryArena& memory_;
    std::unique_ptr<ObjC32HostRuntime> objcRuntime_;
    ObjC32ABICatalog objcCatalog_;
    CAbi32Catalog cAbiCatalog_;
    ObjC32ProxyRegistry proxies_;
    Legacy32GuestHeap heap_;
    Legacy32AudioRuntime audio_;
    Legacy32LocaleRuntime locale_;
    Legacy32CxxAbiRuntime cxxAbi_;
    Legacy32StdlibRuntime stdlib_;
    CAbi32RecipeRuntime cAbiRecipes_;
    Legacy32CoreGraphicsRuntime coreGraphics_;
    std::unique_ptr<Legacy32GuestStdio> stdio_;
    Darwin32SyscallDispatcher* files_ = nullptr;
    std::string guestBundlePath_;
    std::string mainStoryboardName_;
    std::unordered_map<uint32_t, void*> gzipStreams_;
    uint32_t nextGzipHandle_ = 0xf0ffb000U;
    uint32_t nextProxy_ = 0xf8000000U;
    uint32_t nextOpaquePointer_ = 0xf7000000U;
    std::unordered_map<uint32_t, uintptr_t> opaquePointersByGuest_;
    std::unordered_map<uintptr_t, uint32_t> opaquePointersByHost_;
    std::optional<AOT32GuestTransfer> pendingGuestTransfer_;
    std::optional<int32_t> pendingProcessExit_;
    uint64_t nextHostUIPumpMicros_ = 0U;
    uint32_t guestUncaughtExceptionHandler_ = 0;
    std::unordered_set<uint32_t> sjljFrames_;
    std::unordered_set<uint32_t> platformDataPages_;
    struct FastEnumerationBridgeState {
        // Host NSFastEnumerationState is 8 x 64-bit words on the 64-bit Apple host.
        std::array<uint64_t, 8> hostState{};
        std::vector<uintptr_t> pendingItems;
        size_t pendingOffset = 0;
    };
    std::unordered_map<uint32_t, FastEnumerationBridgeState> fastEnumerationStates_;
    uint32_t uiApplicationReturnAddress_ = 0;
    uint32_t uiDelegateClass_ = 0;
    uint32_t uiDelegateObject_ = 0;
    uint8_t uiLifecycleStage_ = 0;
    bool uiUsesStoryboard_ = false;
    struct UIKitStoryboardCall { uint32_t receiver = 0U; ObjC32MethodABI method{}; uint32_t argument = 0U; bool hasArgument = false; };
    struct UIKitStoryboardContext { std::vector<UIKitStoryboardCall> calls; size_t nextIndex = 0U; uint32_t windowObject = 0U; uint32_t controllerObject = 0U; bool viewDidLoadScheduled = false; bool didAppearScheduled = false; };
    std::optional<UIKitStoryboardContext> uikitStoryboardContext_;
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
    struct DeferredObjCCallback {
        uint64_t dueTimeMicros = 0;
        uint32_t receiver = 0;
        ObjC32MethodABI method{};
        uint32_t argument = 0;
        bool hasArgument = false;
    };
    struct DeferredObjCCallbackContext {
        uint32_t returnAddress = 0;
    };
    std::vector<DeferredObjCCallback> deferredObjCCallbacks_;
    std::vector<DeferredObjCCallbackContext> deferredObjCCallbackStack_;
    uint32_t nextDispatchSemaphoreHandle_ = 0xf0ffd000U;
    std::unordered_map<uint32_t, int64_t> dispatchSemaphores_;
    enum class GuestThreadRunState : uint8_t {
        Ready,
        Running,
        Sleeping,
        WaitingCondition,
        WaitingMutex,
        WaitingCxxGuard,
        WaitingUIKitMain,
        Exited
    };
    struct GuestThreadContext {
        uint32_t handle = 0;
        Arm32State state{};
        uint32_t stackBase = 0;
        uint32_t stackSize = 0;
        GuestThreadRunState runState = GuestThreadRunState::Ready;
        uint64_t wakeDeadlineMicros = 0;
        uint32_t waitObject = 0;
        uint32_t waitMutex = 0;
        bool conditionSignaled = false;
    };
    std::vector<GuestThreadContext> guestThreads_;
    std::deque<size_t> readyGuestThreads_;
    std::optional<size_t> currentGuestThread_;
    uint32_t nextGuestThreadHandle_ = 0xf0ff6000U;
    struct ExitCallback {
        uint32_t function = 0U;
        uint32_t argument = 0U;
    };
    std::vector<ExitCallback> exitCallbacks_;
    std::optional<int32_t> exitSequenceCode_;
    struct ModuleInitializerContext {
        Arm32State processEntryState{};
        std::array<uint32_t, 4> arguments{};
        std::vector<uint32_t> encodedTargets;
        size_t nextIndex = 0U;
    };
    std::optional<ModuleInitializerContext> moduleInitializerContext_;
    struct AudioQueueCallbackContext {
        Arm32State returnState{};
    };
    std::optional<AudioQueueCallbackContext> audioQueueCallbackContext_;
    struct UIKitLayerContext {
        enum class Stage : uint8_t { LayerClass, Init, Display };
        Arm32State returnState{};
        uint32_t viewObject = 0U;
        uint32_t layerObject = 0U;
        bool display = false;
        Stage stage = Stage::LayerClass;
    };
    std::vector<UIKitLayerContext> uikitLayerStack_;
    std::unordered_map<uint32_t, uint32_t> guestViewLayers_;
    std::unordered_map<uint32_t, uint32_t> guestLayerViews_;
    struct UIKitLifecycleCallbackContext {
        uint32_t returnAddress = 0;
        uint32_t resultR0 = 0;
        uint32_t resultR1 = 0;
        uint32_t resultR2 = 0;
        uint32_t resultR3 = 0;
        uintptr_t retainedHostArgument = 0;
        uintptr_t retainedHostArgument2 = 0;
    };
    std::vector<UIKitLifecycleCallbackContext> uikitLifecycleCallbackStack_;
    struct UIKitBlockCallbackContext {
        uint32_t returnAddress = 0;
        uint32_t resultR0 = 0;
        uint32_t resultR1 = 0;
        uint32_t resultR2 = 0;
        uint32_t resultR3 = 0;
    };
    std::vector<UIKitBlockCallbackContext> uikitBlockCallbackStack_;
    struct UIKitTableReloadContext {
        enum class Stage : uint8_t { Sections, Rows, Cell };
        uint32_t returnAddress = 0;
        uint32_t resultR0 = 0;
        uint32_t resultR1 = 0;
        uint32_t tableGuestObject = 0;
        uint32_t dataSourceGuestObject = 0;
        uint32_t section = 0;
        uint32_t sectionCount = 1;
        uint32_t row = 0;
        uint32_t rowCount = 0;
        uint32_t visualRow = 0;
        Stage stage = Stage::Sections;
    };
    std::vector<UIKitTableReloadContext> uikitTableReloadStack_;
};

} // namespace mosaic::legacy32
