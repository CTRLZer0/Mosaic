#include <Legacy32PlatformRuntime.h>

#include <Darwin32Syscall.h>
#include <mosaic/appkit/UIKitPresenter.h>
#include <mosaic/nib/NibLoader.h>

#include <array>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <thread>
#include <unordered_map>

namespace mosaic::legacy32 {
namespace {

constexpr uint32_t kUIKitLifecycleContinuation = 0xf0fff000U;
constexpr uint32_t kUIKitStoryboardContinuation = 0xf0fff02cU;
constexpr uint32_t kUIKitMainLoopContinuation = 0xf0fff030U;
constexpr uint32_t kDeferredObjCCallbackContinuation = 0xf0fff034U;
constexpr uint8_t kUILifecycleDidFinish = 1U;
constexpr uint8_t kUILifecycleRunning = 3U;

core::Status storyboardInvalid(std::string message) {
    return core::Status::error(core::StatusCode::InvalidFormat, std::move(message));
}

uint32_t decodeU32(std::span<const uint8_t> bytes) {
    uint32_t value = 0;
    for (size_t i = 0; i < std::min<size_t>(4, bytes.size()); ++i)
        value |= static_cast<uint32_t>(bytes[i]) << (i * 8U);
    return value;
}
core::Status readGuestU32Local(const AOT32MemoryArena& memory, uint32_t address, uint32_t& value) {
    std::array<uint8_t, 4> bytes{};
    auto status = memory.read(address, bytes);
    if (!status) return status;
    value = decodeU32(bytes);
    return core::Status::ok();
}

core::Status guestInstanceSizeLocal(const AOT32MemoryArena& memory, uint32_t classAddress,
                                    uint32_t& size) {
    constexpr uint32_t kDataBitsOffset = 4U * sizeof(uint32_t);
    constexpr uint32_t kInstanceSizeOffset = 2U * sizeof(uint32_t);
    constexpr uint32_t kDataMask = ~uint32_t{0x3U};
    uint32_t dataBits = 0;
    auto status = readGuestU32Local(memory, classAddress + kDataBitsOffset, dataBits);
    if (!status) return status;
    const uint32_t classRO = dataBits & kDataMask;
    if (classRO == 0U) return storyboardInvalid("guest class has no class_ro_t");
    status = readGuestU32Local(memory, classRO + kInstanceSizeOffset, size);
    if (!status) return status;
    if (size < sizeof(uint32_t) || size > 16U * 1024U * 1024U)
        return storyboardInvalid("guest class instance size is invalid");
    return core::Status::ok();
}
void encodeHostUnsigned(uint64_t value, std::span<uint8_t> bytes) {
    for (size_t index = 0; index < bytes.size(); ++index)
        bytes[index] = static_cast<uint8_t>(value >> (index * 8U));
}

core::Status invokeHostNoArgs(ObjC32HostRuntime& runtime, uintptr_t receiver,
                              std::string_view selector) {
    ObjC32HostMethod method;
    auto status = runtime.describeMethod(receiver, selector, false, method);
    if (!status) return status;
    ObjC32HostResult result;
    return runtime.invoke(receiver, method, {}, result);
}

core::Status invokeHostObject(ObjC32HostRuntime& runtime, uintptr_t receiver,
                              std::string_view selector, uintptr_t object) {
    ObjC32HostMethod method;
    auto status = runtime.describeMethod(receiver, selector, false, method);
    if (!status) return status;
    if (method.arguments.size() < 3U)
        return storyboardInvalid("host UIKit method has no object argument");
    ObjC32HostArgument argument;
    argument.type = method.arguments[2];
    argument.bytes.resize(argument.type.size);
    encodeHostUnsigned(object, argument.bytes);
    ObjC32HostResult result;
    const std::array<ObjC32HostArgument, 1> args{std::move(argument)};
    return runtime.invoke(receiver, method, args, result);
}
core::Status invokeHostFrame(ObjC32HostRuntime& runtime, uintptr_t receiver,
                             const nib::NibRect& frame) {
    ObjC32HostMethod method;
    auto status = runtime.describeMethod(receiver, "setFrame:", false, method);
    if (!status) return status;
    if (method.arguments.size() < 3U)
        return storyboardInvalid("host UIView setFrame ABI is incomplete");
    ObjC32HostArgument argument;
    argument.type = method.arguments[2];
    argument.bytes.resize(argument.type.size);
    if (argument.bytes.size() == 4U * sizeof(double)) {
        const std::array<double, 4> values{frame.x, frame.y, frame.width, frame.height};
        std::memcpy(argument.bytes.data(), values.data(), argument.bytes.size());
    } else if (argument.bytes.size() == 4U * sizeof(float)) {
        const std::array<float, 4> values{static_cast<float>(frame.x), static_cast<float>(frame.y),
                                          static_cast<float>(frame.width), static_cast<float>(frame.height)};
        std::memcpy(argument.bytes.data(), values.data(), argument.bytes.size());
    } else {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "host UIView CGRect layout is unsupported");
    }
    ObjC32HostResult result;
    const std::array<ObjC32HostArgument, 1> args{std::move(argument)};
    return runtime.invoke(receiver, method, args, result);
}

} // namespace
core::Status Legacy32PlatformRuntime::beginUIKitStoryboardBootstrap(Arm32State& state,
                                                                    bool& scheduled) {
    scheduled = false;
    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE"); trace && trace[0] && trace[0] != '0')
        std::fprintf(stderr, "[legacy32-storyboard] name=%s bundle=%s\n", mainStoryboardName_.c_str(), guestBundlePath_.c_str());
    if (mainStoryboardName_.empty()) return core::Status::ok();
    if (files_ == nullptr || !objcRuntime_)
        return core::Status::error(core::StatusCode::Unsupported,
                                   "storyboard bootstrap requires VFS and Objective-C runtime");

    const std::string guestStoryboard = guestBundlePath_ + "/Base.lproj/" +
        mainStoryboardName_ + ".storyboardc";
    const auto hostStoryboard = files_->resolveGuestPath(guestStoryboard);
    if (!hostStoryboard.has_value())
        return core::Status::error(core::StatusCode::NotFound,
                                   "main storyboard is not reachable through the guest VFS");

    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE"); trace && trace[0] && trace[0] != '0')
        std::fprintf(stderr, "[legacy32-storyboard] host=%s\n", hostStoryboard->c_str());
    nib::StoryboardSceneDescriptor scene;
    auto status = nib::NibLoader().loadInitialStoryboardScene(*hostStoryboard, scene);
    if (!status) {
        if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE"); trace && trace[0] && trace[0] != '0')
            std::fprintf(stderr, "[legacy32-storyboard] load failed code=%d msg=%s\n",
                         static_cast<int>(status.code), status.message.c_str());
        return status;
    }
    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE"); trace && trace[0] && trace[0] != '0')
        std::fprintf(stderr, "[legacy32-storyboard] scene loaded\n");

    UIKitStoryboardContext context;
    uiUsesStoryboard_ = true;
    const bool traceStoryboard = [] { const char* v = std::getenv("MOSAIC_UIKIT_TRACE"); return v && v[0] && v[0] != '0'; }();
    if (traceStoryboard)
        std::fprintf(stderr, "[legacy32-storyboard] controller=%s root=%u outlets=%zu views=%zu\n",
                     scene.controllerClassName.c_str(), scene.rootViewObject,
                     scene.outlets.size(), scene.viewArchive.objects.size());
    std::unordered_map<uint32_t, uint32_t> guestViews;
    std::unordered_map<uint32_t, uintptr_t> hostViews;
    auto allocateGuest = [&](std::string_view className, uint32_t& object) -> core::Status {
        const auto classAddress = objcCatalog_.guestClassAddress(className);
        if (!classAddress.has_value())
            return core::Status::error(core::StatusCode::NotFound,
                                       "storyboard guest class not found: " + std::string(className));
        uint32_t size = 0U;
        auto local = guestInstanceSizeLocal(memory_, *classAddress, size);
        if (!local) return local;
        local = heap_.allocateZeroed(1U, size, object);
        if (!local) return local;
        std::array<uint8_t, 4> isa{};
        for (size_t i = 0; i < isa.size(); ++i)
            isa[i] = static_cast<uint8_t>((*classAddress >> (i * 8U)) & 0xffU);
        return memory_.write(object, isa);
    };

    auto createHostProxy = [&](std::string_view className, uint32_t& guest,
                               uintptr_t& host) -> core::Status {
        const uintptr_t hostClass = objcRuntime_->resolveClass(className);
        if (hostClass == 0U)
            return core::Status::error(core::StatusCode::Unsupported,
                                       "storyboard host UIKit class unavailable: " + std::string(className));
        ObjC32HostMethod allocMethod;
        auto local = objcRuntime_->describeMethod(hostClass, "alloc", true, allocMethod);
        if (!local) return local;
        ObjC32HostResult allocated;
        local = objcRuntime_->invoke(hostClass, allocMethod, {}, allocated);
        if (!local) return local;
        host = static_cast<uintptr_t>(decodeU32(allocated.bytes));
        if (sizeof(uintptr_t) > sizeof(uint32_t)) {
            uint64_t value = 0;
            for (size_t i = 0; i < std::min(sizeof(value), allocated.bytes.size()); ++i)
                value |= static_cast<uint64_t>(allocated.bytes[i]) << (i * 8U);
            host = static_cast<uintptr_t>(value);
        }
        if (host == 0U) return storyboardInvalid("storyboard host allocation returned nil");
        ObjC32HostMethod initMethod;
        local = objcRuntime_->describeMethod(host, "init", false, initMethod);
        if (local) {
            ObjC32HostResult initialized;
            local = objcRuntime_->invoke(host, initMethod, {}, initialized);
            if (!local) return local;
            uint64_t value = 0;
            for (size_t i = 0; i < std::min(sizeof(value), initialized.bytes.size()); ++i)
                value |= static_cast<uint64_t>(initialized.bytes[i]) << (i * 8U);
            if (value != 0U) host = static_cast<uintptr_t>(value);
        }
        return proxyForHost(host, ObjC32ProxyKind::Object, guest);
    };
    std::function<core::Status(uint32_t)> materializeView;
    materializeView = [&](uint32_t objectIndex) -> core::Status {
        if (guestViews.contains(objectIndex)) return core::Status::ok();
        const auto descriptor = scene.view(objectIndex);
        if (!descriptor.has_value())
            return storyboardInvalid("storyboard view object is not materializable");

        uint32_t guest = 0U;
        uintptr_t host = 0U;
        if (objcCatalog_.guestClassAddress(descriptor->className).has_value()) {
            auto local = allocateGuest(descriptor->className, guest);
            if (!local) return local;
            ObjC32ProxyKind kind = ObjC32ProxyKind::Object;
            local = resolveReceiver(guest, host, kind);
            if (!local) return local;
            if (kind != ObjC32ProxyKind::Object || host == 0U)
                return storyboardInvalid("custom storyboard view has no UIKit shadow");
        } else {
            const std::string className = descriptor->className.empty()
                ? descriptor->originalClassName : descriptor->className;
            auto local = createHostProxy(className, guest, host);
            if (!local) return local;
        }
        guestViews.emplace(objectIndex, guest);
        hostViews.emplace(objectIndex, host);
        if (descriptor->bounds.has_value()) {
            auto local = invokeHostFrame(*objcRuntime_, host, *descriptor->bounds);
            if (!local) return local;
        }
        for (const uint32_t child : descriptor->subviews) {
            if (!scene.view(child).has_value()) {
                if (traceStoryboard)
                    std::fprintf(stderr, "[legacy32-storyboard] skip non-view object=%u class=%.*s\n",
                                 child, static_cast<int>(scene.viewArchive.className(child).size()),
                                 scene.viewArchive.className(child).data());
                continue;
            }
            auto local = materializeView(child);
            if (!local) return local;
            local = invokeHostObject(*objcRuntime_, host, "addSubview:", hostViews.at(child));
            if (!local) return local;
        }
        return core::Status::ok();
    };

    uint32_t controller = 0U;
    status = allocateGuest(scene.controllerClassName, controller);
    if (!status) return status;
    uintptr_t hostController = 0U;
    ObjC32ProxyKind controllerKind = ObjC32ProxyKind::Object;
    status = resolveReceiver(controller, hostController, controllerKind);
    if (!status) return status;
    if (controllerKind != ObjC32ProxyKind::Object || hostController == 0U)
        return storyboardInvalid("storyboard controller has no UIKit shadow");
    context.controllerObject = controller;
    if (traceStoryboard)
        std::fprintf(stderr, "[legacy32-storyboard] controller guest=%08x host=%p\n",
                     controller, reinterpret_cast<void*>(hostController));

    status = materializeView(scene.rootViewObject);
    if (!status) return status;
    status = invokeHostObject(*objcRuntime_, hostController, "setView:",
                              hostViews.at(scene.rootViewObject));
    if (!status) return status;
    uint32_t guestWindow = 0U;
    uintptr_t hostWindow = 0U;
    status = createHostProxy("UIWindow", guestWindow, hostWindow);
    if (!status) return status;
    context.windowObject = guestWindow;
    if (traceStoryboard)
        std::fprintf(stderr, "[legacy32-storyboard] window guest=%08x host=%p\n",
                     guestWindow, reinterpret_cast<void*>(hostWindow));
    status = invokeHostObject(*objcRuntime_, hostWindow, "setRootViewController:", hostController);
    if (!status) return status;
    status = invokeHostNoArgs(*objcRuntime_, hostWindow, "makeKeyAndVisible");
    if (!status) return status;

    if (const auto setter = guestInstanceMethod(uiDelegateObject_, "setWindow:"); setter.has_value())
        context.calls.push_back({uiDelegateObject_, *setter, guestWindow, true});

    for (const auto& outlet : scene.outlets) {
        if (outlet.property == "view") continue;
        const auto found = guestViews.find(outlet.destinationObject);
        if (found == guestViews.end()) continue;
        std::string selector = "set";
        if (!outlet.property.empty()) {
            selector.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(outlet.property[0]))));
            selector.append(outlet.property.substr(1));
        }
        selector.push_back(':');
        if (const auto setter = guestInstanceMethod(controller, selector); setter.has_value())
            context.calls.push_back({controller, *setter, found->second, true});
    }
    uikitStoryboardContext_ = std::move(context);
    if (uikitStoryboardContext_->calls.empty())
        return core::Status::ok();
    scheduled = true;
    return scheduleUIKitStoryboardCall(state);
}

core::Status Legacy32PlatformRuntime::scheduleUIKitStoryboardCall(Arm32State& state) {
    if (!uikitStoryboardContext_.has_value())
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "storyboard continuation has no active context");
    auto& context = *uikitStoryboardContext_;
    if (context.nextIndex >= context.calls.size())
        return scheduleUIApplicationLaunch(state);
    const auto& call = context.calls[context.nextIndex];
    if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE"); trace && trace[0] && trace[0] != '0')
        std::fprintf(stderr, "[legacy32-storyboard] call %zu/%zu receiver=%08x selector=%s imp=%08x arg=%08x\n",
                     context.nextIndex + 1U, context.calls.size(), call.receiver,
                     call.method.selector.c_str(), call.method.guestIMP, call.argument);
    if (call.method.guestIMP == 0U || call.method.guestSelectorAddress == 0U)
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "storyboard guest call is incomplete");
    state.r[0] = call.receiver;
    state.r[1] = call.method.guestSelectorAddress;
    state.r[2] = call.hasArgument ? call.argument : 0U;
    state.r[3] = 0U;
    state.lr = kUIKitStoryboardContinuation;
    pendingGuestTransfer_ = AOT32GuestTransfer{call.method.guestIMP};
    return core::Status::ok();
}
core::Status Legacy32PlatformRuntime::continueUIKitStoryboardBootstrap(Arm32State& state) {
    if (!uikitStoryboardContext_.has_value())
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "storyboard continuation has no active context");
    ++uikitStoryboardContext_->nextIndex;
    return scheduleUIKitStoryboardCall(state);
}

core::Status Legacy32PlatformRuntime::scheduleUIApplicationLaunch(Arm32State& state) {
    constexpr std::string_view didFinish = "application:didFinishLaunchingWithOptions:";
    constexpr std::string_view legacyDidFinish = "applicationDidFinishLaunching:";
    auto method = objcCatalog_.lookupGuest(uiDelegateClass_, didFinish, false);
    if (!method.has_value()) method = objcCatalog_.lookupGuest(uiDelegateClass_, legacyDidFinish, false);
    if (!method.has_value()) {
        uiLifecycleStage_ = kUILifecycleRunning;
        const char* noLoop = std::getenv("MOSAIC_LEGACY32_NO_UI_LOOP");
        if (noLoop != nullptr && noLoop[0] != '\0' && noLoop[0] != '0') {
            state.r[0] = 0U;
            state.lr = uiApplicationReturnAddress_;
            return core::Status::ok();
        }
        return runUIKitMainLoopSlice(state);
    }
    if (method->guestIMP == 0U || method->guestSelectorAddress == 0U)
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "UIApplicationMain launch method is incomplete");
    state.r[0] = uiDelegateObject_;
    state.r[1] = method->guestSelectorAddress;
    state.r[2] = 0U;
    state.r[3] = 0U;
    state.lr = kUIKitLifecycleContinuation;
    uiLifecycleStage_ = kUILifecycleDidFinish;
    pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
    return core::Status::ok();
}
core::Status Legacy32PlatformRuntime::scheduleDueDeferredObjCCallback(Arm32State& state,
                                                                      bool& scheduled) {
    scheduled = false;
    if (deferredObjCCallbacks_.empty()) return core::Status::ok();
    const uint64_t now = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
    const auto due = std::min_element(
        deferredObjCCallbacks_.begin(), deferredObjCCallbacks_.end(),
        [](const DeferredObjCCallback& lhs, const DeferredObjCCallback& rhs) {
            return lhs.dueTimeMicros < rhs.dueTimeMicros;
        });
    if (due == deferredObjCCallbacks_.end() || due->dueTimeMicros > now)
        return core::Status::ok();

    DeferredObjCCallback callback = *due;
    deferredObjCCallbacks_.erase(due);
    if (callback.receiver == 0U || callback.method.guestIMP == 0U ||
        callback.method.guestSelectorAddress == 0U) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "deferred Objective-C callback is incomplete");
    }
    deferredObjCCallbackStack_.push_back({state.lr});
    state.r[0] = callback.receiver;
    state.r[1] = callback.method.guestSelectorAddress;
    state.r[2] = callback.hasArgument ? callback.argument : 0U;
    state.r[3] = 0U;
    state.lr = kDeferredObjCCallbackContinuation;
    pendingGuestTransfer_ = AOT32GuestTransfer{callback.method.guestIMP};
    scheduled = true;
    return core::Status::ok();
}

core::Status Legacy32PlatformRuntime::runUIKitMainLoopSlice(Arm32State& state) {
    MosaicUIKitPresenterPumpEvents();
    state.lr = kUIKitMainLoopContinuation;

    if (uikitStoryboardContext_.has_value()) {
        auto& context = *uikitStoryboardContext_;
        if (!context.viewDidLoadScheduled) {
            context.viewDidLoadScheduled = true;
            if (const auto method = guestInstanceMethod(context.controllerObject, "viewDidLoad");
                method.has_value()) {
                if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
                    trace && trace[0] && trace[0] != '0')
                    std::fprintf(stderr, "[legacy32-storyboard] post-launch viewDidLoad receiver=%08x imp=%08x\n",
                                 context.controllerObject, method->guestIMP);
                state.r[0] = context.controllerObject;
                state.r[1] = method->guestSelectorAddress;
                state.r[2] = state.r[3] = 0U;
                pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
                return core::Status::ok();
            }
        }
        if (!context.didAppearScheduled) {
            context.didAppearScheduled = true;
            if (const auto method = guestInstanceMethod(context.controllerObject, "viewDidAppear:");
                method.has_value()) {
                if (const char* trace = std::getenv("MOSAIC_UIKIT_TRACE");
                    trace && trace[0] && trace[0] != '0')
                    std::fprintf(stderr, "[legacy32-storyboard] post-launch viewDidAppear receiver=%08x imp=%08x\n",
                                 context.controllerObject, method->guestIMP);
                state.r[0] = context.controllerObject;
                state.r[1] = method->guestSelectorAddress;
                state.r[2] = 0U;
                state.r[3] = 0U;
                pendingGuestTransfer_ = AOT32GuestTransfer{method->guestIMP};
                return core::Status::ok();
            }
        }
    }

    bool scheduled = false;
    auto status = schedulePendingUIKitLifecycle(state, true, scheduled);
    if (!status || scheduled) return status;
    status = schedulePendingUIKitTableReload(state, true, scheduled);
    if (!status || scheduled) return status;
    status = schedulePendingUIKitBlock(state, true, scheduled);
    if (!status || scheduled) return status;
    status = scheduleDueDeferredObjCCallback(state, scheduled);
    if (!status || scheduled) return status;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    state.r[0] = 0U;
    state.r[1] = state.r[2] = state.r[3] = 0U;
    state.lr = kUIKitMainLoopContinuation;
    pendingGuestTransfer_ = AOT32GuestTransfer{kUIKitMainLoopContinuation};
    return core::Status::ok();
}

} // namespace mosaic::legacy32
