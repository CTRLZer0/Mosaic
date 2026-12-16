// Mosaic — Windows guest Objective-C bridge backed by CTRLZer0 libobjc2.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#if defined(_WIN32) && defined(MOSAIC_USE_LIBOBJC2)

#include "LibObjC2ABI.h"
#include "RuntimeBridgeInternal.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <mosaic/core/Log.h>
#include <mosaic/core/Status.h>
#include <mosaic/exec/AArch64GuestExecutor.h>

namespace mosaic::objc {
namespace {

namespace runtime = detail::libobjc2;

struct GuestMethodPayload {
    uint64_t implementation = 0;
    uint64_t ownerClass = 0;
    std::string types;
    bool classMethod = false;
};
struct BridgeState {
    std::mutex mutex;
    std::unordered_map<uint64_t, runtime::Class> shadowByGuest;
    std::unordered_map<runtime::Class, uint64_t> guestByShadow;
    std::unordered_map<std::string, uint64_t> guestByName;
    std::unordered_map<uint64_t, std::string> classImagePaths;
    std::unordered_map<uint64_t, uint64_t> pendingSuperclassByGuest;
    std::unordered_map<runtime::Method, GuestMethodPayload> guestMethods;
    std::unordered_map<runtime::Class, size_t> guestInstanceSizes;
    std::unordered_set<runtime::Class> hostClasses;
    std::unordered_set<runtime::Object> hostObjects;
    std::unordered_map<uint64_t, std::unordered_map<runtime::Object, size_t>>
        autoreleasesByPool;
    std::vector<detail::CategoryDescriptor> pendingCategories;
};

BridgeState& bridgeState() {
    static auto* state = new BridgeState;
    return *state;
}

thread_local std::vector<uint64_t> hostAutoreleasePoolStack;

runtime::Object guestMethodSentinel(runtime::Object, runtime::Selector, ...) {
    return nullptr;
}

runtime::Class runtimeClassFromToken(BridgeState& state, uint64_t token);
uint64_t tokenFromRuntimeClass(BridgeState& state, runtime::Class cls);

// Guest-visible AArch64 stubs used as the published IMP for host-backed
// Foundation methods that are otherwise serviced by the Win32 runtime.
// Layout: [0] mov x0, #0; [1] ret; [2] ret (return self/unchanged); [3] nop.
alignas(16) uint32_t gWindowsGuestStubCode[4] = {
    0xD2800000U, 0xD65F03C0U, 0xD65F03C0U, 0xD503201FU};

// libobjc2 class objects live in host memory, but Swift's runtime reads the
// Objective-C class header (notably the Swift-metadata flag at +0x20) directly
// from the class pointer returned by objc_lookUpClass/OBJC_CLASS imports.
// Publish a bounded read-only view of the class object so those guest loads
// observe the real runtime state while guest writes stay rejected.
void exposeHostClassObject(runtime::Class cls) {
    if (cls == nullptr) return;
    mosaic::exec::registerHostReadableRange(
        reinterpret_cast<uint64_t>(cls), 0x100);
}

void exposeHostClassPair(runtime::Class cls) {
    if (cls == nullptr) return;
    exposeHostClassObject(cls);
    if (auto meta = runtime::object_getClass(runtime::objectFromClass(cls));
        meta != nullptr) {
        exposeHostClassObject(meta);
    }
}

void makeHostClassPermanent(runtime::Class cls) {
    if (cls != nullptr) {
        runtime::mosaic_objc_mark_class_permanent_instances(cls);
    }
}

void exposeHostObjectMemory(runtime::Object object, size_t size) {
    if (object == nullptr || size == 0) return;
    const auto address = reinterpret_cast<uint64_t>(object);
    mosaic::exec::registerHostReadableRange(address, size);
    mosaic::exec::registerHostWritableRange(address, size);
}

runtime::Object createHostInstance(runtime::Class cls, size_t requestedExtraBytes) {
    if (cls == nullptr) return nullptr;
    size_t declaredSize = 0;
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (const auto found = state.guestInstanceSizes.find(cls);
            found != state.guestInstanceSizes.end()) {
            declaredSize = found->second;
        }
    }
    const size_t runtimeSize = runtime::class_getInstanceSize(cls);
    const size_t baseSize = std::max(runtimeSize, declaredSize);
    size_t extraBytes = requestedExtraBytes;
    if (baseSize > runtimeSize) {
        const size_t delta = baseSize - runtimeSize;
        if (extraBytes > SIZE_MAX - delta) return nullptr;
        extraBytes += delta;
    }
    // Guest Swift classes with Objective-C ancestry can have a class_ro_t
    // instanceStart of zero that the Objective-C realization step later
    // slides by the superclass instance size. Allocate a small conservative
    // reserve so a first instance created before metadata realization does
    // not run past the host shadow allocation.
    if (declaredSize != 0) {
        constexpr size_t kLayoutSlideReserve = 0x40;
        if (extraBytes > SIZE_MAX - kLayoutSlideReserve) return nullptr;
        extraBytes += kLayoutSlideReserve;
    }
    auto object = runtime::class_createInstance(cls, extraBytes);
    if (object == nullptr) return nullptr;
    if (std::getenv("MOSAIC_TRACE_SUPER") != nullptr) {
        const char* name = runtime::class_getName(cls);
        if (name != nullptr && std::strstr(name, "IDEUsageReporter") != nullptr) {
            uint64_t isa = 0;
            std::memcpy(&isa, object, sizeof(isa));
            std::fprintf(stderr,
                         "[MosaicAlloc] class=%s cls=%p object=%p isa=0x%llx runtimeSize=%zu declaredSize=%zu extra=%zu\n",
                         name, static_cast<void*>(cls), object,
                         static_cast<unsigned long long>(isa), runtimeSize,
                         declaredSize, extraBytes);
            std::fflush(stderr);
        }
    }
    const size_t allocatedSize = runtimeSize + extraBytes;
    exposeHostObjectMemory(object, allocatedSize == 0 ? sizeof(void*) : allocatedSize);
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    state.hostObjects.insert(object);
    return object;
}

core::Status installMethods(BridgeState& state, runtime::Class cls,
                            uint64_t guestOwner,
                            const std::vector<detail::MethodDescriptor>& methods,
                            bool classMethod, bool replaceExisting) {
    runtime::Class target = cls;
    if (classMethod) {
        target = runtime::object_getClass(runtime::objectFromClass(cls));
        if (target == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 could not resolve guest metaclass");
        }
    }
    for (const auto& method : methods) {
        if (method.selector == nullptr || method.implementation == 0) continue;
        if (!detail::isRegisteredSelector(method.selector)) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "Objective-C method selector is not interned");
        }
        const auto selector = reinterpret_cast<runtime::Selector>(method.selector);
        const auto sentinel = &guestMethodSentinel;
        if (replaceExisting) {
            runtime::class_replaceMethod(target, selector, sentinel, method.types.c_str());
        } else if (!runtime::class_addMethod(target, selector, sentinel, method.types.c_str())) {
            runtime::class_replaceMethod(target, selector, sentinel, method.types.c_str());
        }

        const runtime::Method registered = classMethod
            ? runtime::class_getClassMethod(cls, selector)
            : runtime::class_getInstanceMethod(cls, selector);
        if (registered == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 did not expose a registered guest method");
        }
        state.guestMethods.insert_or_assign(
            registered,
            GuestMethodPayload{method.implementation, guestOwner,
                               method.types, classMethod});
    }
    return core::Status::ok();
}

core::Status tryInstallCategory(BridgeState& state,
                                const detail::CategoryDescriptor& category,
                                ObjectiveCImageInfo* info, bool& installed) {
    runtime::Class targetClass = nullptr;
    if (const auto target = state.shadowByGuest.find(category.targetClass);
        target != state.shadowByGuest.end()) {
        targetClass = target->second;
    } else if (state.hostClasses.contains(
                   reinterpret_cast<runtime::Class>(category.targetClass))) {
        targetClass = reinterpret_cast<runtime::Class>(category.targetClass);
    }
    if (targetClass == nullptr) {
        installed = false;
        return core::Status::ok();
    }
    auto status = installMethods(state, targetClass, category.targetClass,
                                 category.instanceMethods, false, true);
    if (!status) return status;
    status = installMethods(state, targetClass, category.targetClass,
                            category.classMethods, true, true);
    if (!status) return status;
    for (const uint64_t protocol : category.protocols) {
        if (protocol != 0) {
            (void)runtime::class_addProtocol(
                targetClass, reinterpret_cast<runtime::Protocol*>(protocol));
        }
    }

    if (info != nullptr) {
        ++info->categoriesRegistered;
        info->methodsRegistered +=
            category.instanceMethods.size() + category.classMethods.size();
    }
    installed = true;
    return core::Status::ok();
}

core::Status applyPendingCategories(BridgeState& state, ObjectiveCImageInfo* info) {
    auto it = state.pendingCategories.begin();
    while (it != state.pendingCategories.end()) {
        bool installed = false;
        auto status = tryInstallCategory(state, *it, info, installed);
        if (!status) return status;
        if (installed) {
            it = state.pendingCategories.erase(it);
        } else {
            ++it;
        }
    }
    return core::Status::ok();
}

void resolvePendingSuperclasses(BridgeState& state) {
    auto it = state.pendingSuperclassByGuest.begin();
    while (it != state.pendingSuperclassByGuest.end()) {
        const auto child = state.shadowByGuest.find(it->first);
        const auto parent = state.shadowByGuest.find(it->second);
        if (child == state.shadowByGuest.end() || parent == state.shadowByGuest.end()) {
            ++it;
            continue;
        }
        runtime::class_setSuperclass(child->second, parent->second);
        it = state.pendingSuperclassByGuest.erase(it);
    }
}

core::Status registerClass(BridgeState& state,
                           const detail::ClassDescriptor& descriptor,
                           ObjectiveCImageInfo& info, bool& registered) {
    registered = false;
    if (descriptor.address == 0 || descriptor.name.empty()) {
        registered = true;
        return core::Status::ok();
    }
    if (state.shadowByGuest.contains(descriptor.address)) {
        registered = true;
        return core::Status::ok();
    }
    if (const auto byName = state.guestByName.find(descriptor.name);
        byName != state.guestByName.end()) {
        // Darwin's Objective-C runtime keeps the first class registered for a
        // name and ignores later definitions. Two Swift overlay generations
        // can carry the same private class name, so alias the second guest
        // metadata address to the already-registered runtime class.
        const auto existingShadow = state.shadowByGuest.find(byName->second);
        if (existingShadow != state.shadowByGuest.end()) {
            state.shadowByGuest.emplace(descriptor.address, existingShadow->second);
            if (descriptor.metaClassAddress != 0) {
                state.shadowByGuest.emplace(descriptor.metaClassAddress,
                                            existingShadow->second);
            }
            for (const uint64_t protocol : descriptor.protocols) {
                if (protocol != 0) {
                    (void)runtime::class_addProtocol(
                        existingShadow->second,
                        reinterpret_cast<runtime::Protocol*>(protocol));
                }
            }
            registered = true;
            return core::Status::ok();
        }
        return core::Status::error(
            core::StatusCode::Unsupported,
            "Objective-C guest class name conflicts with an existing libobjc2 shadow class: " +
                descriptor.name);
    }

    runtime::Class superclass = nullptr;
    bool superclassPending = false;
    if (descriptor.superclass != 0) {
        const auto super = state.shadowByGuest.find(descriptor.superclass);
        if (super != state.shadowByGuest.end()) {
            superclass = super->second;
        } else if (state.hostClasses.contains(
                       reinterpret_cast<runtime::Class>(descriptor.superclass))) {
            superclass = reinterpret_cast<runtime::Class>(descriptor.superclass);
        } else {
            superclassPending = true;
        }
    }

    if (runtime::objc_getClass(descriptor.name.c_str()) != nullptr) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "Objective-C guest class conflicts with an existing libobjc2 class");
    }

    runtime::Class cls = runtime::objc_allocateClassPair(
        superclass, descriptor.name.c_str(), 0);
    if (cls == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 could not allocate a guest shadow class");
    }
    auto status = installMethods(state, cls, descriptor.address,
                                 descriptor.instanceMethods, false, false);
    if (!status) {
        runtime::objc_disposeClassPair(cls);
        return status;
    }
    status = installMethods(state, cls, descriptor.address,
                            descriptor.classMethods, true, false);
    if (!status) {
        runtime::objc_disposeClassPair(cls);
        return status;
    }

    makeHostClassPermanent(cls);
    runtime::objc_registerClassPair(cls);
    for (const uint64_t protocol : descriptor.protocols) {
        if (protocol != 0) {
            (void)runtime::class_addProtocol(
                cls, reinterpret_cast<runtime::Protocol*>(protocol));
        }
    }
    exposeHostClassPair(cls);
    if (descriptor.instanceSize != 0) {
        state.guestInstanceSizes.insert_or_assign(cls, descriptor.instanceSize);
    }
    state.shadowByGuest.emplace(descriptor.address, cls);
    if (descriptor.metaClassAddress != 0) {
        // Guest ARM64 code passes the current metaclass to
        // objc_msgSendSuper2 for class-method super sends. Mapping the guest
        // metaclass to the shadow class lets superclass resolution land on the
        // guest superclass token, which class_getClassMethod then searches via
        // the shadow metaclass.
        state.shadowByGuest.emplace(descriptor.metaClassAddress, cls);
    }
    state.guestByShadow.emplace(cls, descriptor.address);
    state.guestByName.emplace(descriptor.name, descriptor.address);
    if (superclassPending) {
        state.pendingSuperclassByGuest.insert_or_assign(
            descriptor.address, descriptor.superclass);
    }
    resolvePendingSuperclasses(state);

    ++info.classesRegistered;
    info.methodsRegistered += descriptor.methodCount;
    info.ivarsRegistered += descriptor.ivarCount;
    registered = true;
    return core::Status::ok();
}

}  // namespace

uint64_t internSelector(std::string_view name) {
    return reinterpret_cast<uint64_t>(detail::registerSelectorName(name));
}

std::string_view selectorName(uint64_t selector) {
    runtime::ensureRuntimeInitialized();
    if (selector == 0) return {};
    const auto registered = reinterpret_cast<SEL>(selector);
    if (!detail::isRegisteredSelector(registered)) return {};
    const char* name = runtime::sel_getName(reinterpret_cast<runtime::Selector>(selector));
    return name != nullptr ? std::string_view(name) : std::string_view{};
}
std::optional<uint64_t> classAddress(std::string_view className) {
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    const auto found = state.guestByName.find(std::string(className));
    if (found == state.guestByName.end()) return std::nullopt;
    return found->second;
}

std::optional<uint64_t> superclassAddress(uint64_t classValue) {
    if (classValue == 0) return std::nullopt;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    const auto shadow = state.shadowByGuest.find(classValue);
    if (shadow == state.shadowByGuest.end()) return std::nullopt;
    const runtime::Class superclass = runtime::class_getSuperclass(shadow->second);
    if (superclass == nullptr) return uint64_t{0};
    const auto guest = state.guestByShadow.find(superclass);
    if (guest != state.guestByShadow.end()) return guest->second;
    if (state.hostClasses.contains(superclass)) {
        return reinterpret_cast<uint64_t>(superclass);
    }
    return std::nullopt;
}

std::optional<ObjectiveCMethodResolution> resolveMethod(
    uint64_t classValue, uint64_t selector, bool classMethod) {
    if (classValue == 0 || selector == 0) return std::nullopt;
    runtime::ensureRuntimeInitialized();
    if (!detail::isRegisteredSelector(reinterpret_cast<SEL>(selector))) return std::nullopt;

    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    runtime::Class resolvedClass = nullptr;
    if (const auto shadow = state.shadowByGuest.find(classValue);
        shadow != state.shadowByGuest.end()) {
        resolvedClass = shadow->second;
    } else if (const auto host = reinterpret_cast<runtime::Class>(classValue);
               state.hostClasses.contains(host)) {
        resolvedClass = host;
    } else if (state.guestByShadow.contains(
                   reinterpret_cast<runtime::Class>(classValue))) {
        // Host-created instances of guest shadow classes store the shadow
        // class pointer as their isa; accept that pointer as a class token too.
        resolvedClass = reinterpret_cast<runtime::Class>(classValue);
    }
    if (resolvedClass == nullptr) return std::nullopt;

    const auto runtimeSelector = reinterpret_cast<runtime::Selector>(selector);
    const runtime::Method method = classMethod
        ? runtime::class_getClassMethod(resolvedClass, runtimeSelector)
        : runtime::class_getInstanceMethod(resolvedClass, runtimeSelector);
    if (method == nullptr) return std::nullopt;

    const auto payload = state.guestMethods.find(method);
    if (payload == state.guestMethods.end()) return std::nullopt;

    ObjectiveCMethodResolution result;
    result.implementation = payload->second.implementation;
    result.ownerClass = payload->second.ownerClass;
    result.typeEncoding = payload->second.types;
    result.classMethod = payload->second.classMethod;
    return result;
}
void initializeRuntimeBridge() {
    runtime::ensureRuntimeInitialized();
    core::logMessage(core::LogLevel::Info, "objc",
                     "CTRLZer0 libobjc2 runtime bridge initialized");
}

bool hasNativeClass(std::string_view className) {
    return nativeClass(className) != nullptr;
}

void* nativeClass(std::string_view className) {
    runtime::ensureRuntimeInitialized();
    const std::string terminated(className);
    const auto cls = runtime::classFromObject(
        runtime::objc_getClass(terminated.c_str()));
    exposeHostClassPair(cls);
    if (cls != nullptr) {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        state.hostClasses.insert(cls);
        if (const auto meta = runtime::object_getClass(
                runtime::objectFromClass(cls));
            meta != nullptr) {
            state.hostClasses.insert(meta);
        }
    }
    return static_cast<void*>(cls);
}

void* nativeMetaClass(std::string_view className) {
    const auto cls = static_cast<runtime::Class>(nativeClass(className));
    if (cls == nullptr) return nullptr;
    const auto meta = runtime::object_getClass(runtime::objectFromClass(cls));
    exposeHostClassObject(meta);
    return static_cast<void*>(meta);
}

core::Status ensureWindowsHostClass(std::string_view className,
                                    std::string_view superclassName,
                                    void*& outClass) {
    runtime::ensureRuntimeInitialized();
    const std::string name(className);
    const std::string superName(superclassName);
    if (auto existing = runtime::objc_getClass(name.c_str()); existing != nullptr) {
        const auto cls = runtime::classFromObject(existing);
        makeHostClassPermanent(cls);
        exposeHostClassPair(cls);
        {
            auto& state = bridgeState();
            std::lock_guard lock(state.mutex);
            state.hostClasses.insert(cls);
            if (auto meta = runtime::object_getClass(runtime::objectFromClass(cls)); meta != nullptr) {
                state.hostClasses.insert(meta);
            }
        }
        outClass = static_cast<void*>(cls);
        return core::Status::ok();
    }

    runtime::Class superclass = nullptr;
    if (!superName.empty()) {
        auto superObject = runtime::objc_getClass(superName.c_str());
        if (superObject == nullptr) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "libobjc2 host superclass is unavailable");
        }
        superclass = runtime::classFromObject(superObject);
    }

    runtime::Class cls = runtime::objc_allocateClassPair(superclass, name.c_str(), 0);
    if (cls == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 could not allocate host compatibility class");
    }
    makeHostClassPermanent(cls);
    runtime::objc_registerClassPair(cls);
    exposeHostClassPair(cls);
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        state.hostClasses.insert(cls);
        if (auto meta = runtime::object_getClass(runtime::objectFromClass(cls)); meta != nullptr) {
            state.hostClasses.insert(meta);
        }
    }
    outClass = static_cast<void*>(cls);
    return core::Status::ok();
}

void* createWindowsHostObject(void* hostClass) {
    if (hostClass == nullptr) return nullptr;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    {
        std::lock_guard lock(state.mutex);
        if (!state.hostClasses.contains(static_cast<runtime::Class>(hostClass))) return nullptr;
    }
    return static_cast<void*>(createHostInstance(
        static_cast<runtime::Class>(hostClass), 0));
}

void* createWindowsGuestObject(uint64_t guestClass) {
    if (guestClass == 0) return nullptr;
    runtime::ensureRuntimeInitialized();
    runtime::Class shadowClass = nullptr;
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        const auto shadow = state.shadowByGuest.find(guestClass);
        if (shadow == state.shadowByGuest.end()) return nullptr;
        shadowClass = shadow->second;
    }
    return static_cast<void*>(createHostInstance(shadowClass, 0));
}

core::Status allocateWindowsHostClass(void* superclass,
                                      std::string_view className,
                                      size_t extraBytes,
                                      void*& outClass) {
    runtime::ensureRuntimeInitialized();
    const std::string name(className);
    auto& state = bridgeState();
    if (superclass != nullptr) {
        std::lock_guard lock(state.mutex);
        if (!state.hostClasses.contains(static_cast<runtime::Class>(superclass))) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "libobjc2 superclass is not a tracked host class");
        }
    }
    auto cls = runtime::objc_allocateClassPair(
        static_cast<runtime::Class>(superclass), name.c_str(), extraBytes);
    if (cls == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 could not allocate host class");
    }
    makeHostClassPermanent(cls);
    exposeHostClassPair(cls);
    {
        std::lock_guard lock(state.mutex);
        state.hostClasses.insert(cls);
        if (auto meta = runtime::object_getClass(runtime::objectFromClass(cls)); meta != nullptr) {
            state.hostClasses.insert(meta);
        }
    }
    outClass = static_cast<void*>(cls);
    return core::Status::ok();
}

void registerWindowsHostClass(void* hostClass) {
    if (hostClass == nullptr) return;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    {
        std::lock_guard lock(state.mutex);
        if (!state.hostClasses.contains(static_cast<runtime::Class>(hostClass))) return;
    }
    runtime::objc_registerClassPair(static_cast<runtime::Class>(hostClass));
}

core::Status addWindowsGuestMethod(void* hostClass, uint64_t selector,
                                   uint64_t guestImplementation,
                                   std::string_view typeEncoding,
                                   bool& added) {
    added = false;
    if (hostClass == nullptr || selector == 0 || guestImplementation == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "invalid libobjc2 class_addMethod arguments");
    }
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    auto cls = static_cast<runtime::Class>(hostClass);
    {
        std::lock_guard lock(state.mutex);
        if (!state.hostClasses.contains(cls)) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "libobjc2 class_addMethod target is not tracked");
        }
    }
    auto sel = reinterpret_cast<runtime::Selector>(selector);
    if (!detail::isRegisteredSelector(reinterpret_cast<SEL>(selector))) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "libobjc2 class_addMethod selector is not interned");
    }
    const std::string types(typeEncoding);
    added = runtime::class_addMethod(cls, sel, &guestMethodSentinel,
                                     types.c_str()) != 0;
    if (!added) return core::Status::ok();
    const auto method = runtime::class_getInstanceMethod(cls, sel);
    if (method == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 lost the newly-added guest method");
    }
    std::lock_guard lock(state.mutex);
    state.guestMethods.insert_or_assign(
        method, GuestMethodPayload{guestImplementation,
            reinterpret_cast<uint64_t>(hostClass), types, false});
    return core::Status::ok();
}

uint64_t windowsGuestStubCodeAddress() {
    return reinterpret_cast<uint64_t>(gWindowsGuestStubCode);
}

size_t windowsGuestStubCodeSize() {
    return sizeof(gWindowsGuestStubCode);
}

uint64_t windowsGuestReturnZeroStubAddress() {
    return reinterpret_cast<uint64_t>(&gWindowsGuestStubCode[0]);
}

uint64_t windowsGuestReturnSelfStubAddress() {
    return reinterpret_cast<uint64_t>(&gWindowsGuestStubCode[2]);
}

core::Status addWindowsHostMethodStub(void* hostClass, bool classMethod,
                                      uint64_t selector,
                                      std::string_view typeEncoding,
                                      bool returnSelf) {
    if (hostClass == nullptr || selector == 0 || typeEncoding.empty()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "invalid Windows host method stub arguments");
    }
    runtime::ensureRuntimeInitialized();
    auto cls = static_cast<runtime::Class>(hostClass);
    runtime::Class target = cls;
    if (classMethod) {
        target = runtime::object_getClass(runtime::objectFromClass(cls));
        if (target == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 could not resolve host metaclass");
        }
    }
    bool added = false;
    const uint64_t implementation = returnSelf
        ? windowsGuestReturnSelfStubAddress()
        : windowsGuestReturnZeroStubAddress();
    const auto status = addWindowsGuestMethod(
        target, selector, implementation, typeEncoding, added);
    if (std::getenv("MOSAIC_TRACE_STUBS") != nullptr) {
        const char* name = runtime::sel_getName(
            reinterpret_cast<runtime::Selector>(selector));
        std::fprintf(stderr,
                     "[MosaicStub] cls=%p meta=%d sel=%s added=%d status=%d\n",
                     hostClass, classMethod ? 1 : 0,
                     name == nullptr ? "<null>" : name,
                     added ? 1 : 0, status ? 1 : 0);
    }
    return status;
}

bool isWindowsHostClass(void* hostClass) {
    if (hostClass == nullptr) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    return state.hostClasses.contains(static_cast<runtime::Class>(hostClass));
}

bool isWindowsHostSubclassOf(void* hostClass, void* superclass) {
    if (hostClass == nullptr || superclass == nullptr) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    auto cls = static_cast<runtime::Class>(hostClass);
    const auto target = static_cast<runtime::Class>(superclass);
    if (!state.hostClasses.contains(cls) ||
        !state.hostClasses.contains(target)) return false;
    for (; cls != nullptr; cls = runtime::class_getSuperclass(cls)) {
        if (cls == target) return true;
    }
    return false;
}

core::Status ensureWindowsHostBlockClasses() {
    runtime::ensureRuntimeInitialized();
    static std::mutex blockMutex;
    static bool initialized = false;
    std::lock_guard blockLock(blockMutex);
    if (initialized) return core::Status::ok();

    void* nsObject = nullptr;
    auto status = ensureWindowsHostClass("NSObject", {}, nsObject);
    if (!status) return status;
    (void)runtime::objc_create_block_classes_as_subclasses_of(
        static_cast<runtime::Class>(nsObject));

    constexpr std::array<std::string_view, 5> kBlockClasses{
        "_NSConcreteGlobalBlock", "_NSConcreteStackBlock",
        "_NSConcreteMallocBlock", "_NSConcreteAutoBlock",
        "_NSConcreteFinalizingBlock"};
    auto& state = bridgeState();
    std::lock_guard stateLock(state.mutex);
    for (const auto name : kBlockClasses) {
        const auto object = runtime::objc_getClass(std::string(name).c_str());
        if (object == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 did not register concrete Block classes");
        }
        const auto cls = runtime::classFromObject(object);
        exposeHostClassPair(cls);
        state.hostClasses.insert(cls);
        if (const auto meta = runtime::object_getClass(runtime::objectFromClass(cls));
            meta != nullptr) {
            state.hostClasses.insert(meta);
        }
    }
    initialized = true;
    return core::Status::ok();
}

std::optional<uint64_t> windowsHostBlockClassStorage(std::string_view symbolName) {
    const auto status = ensureWindowsHostBlockClasses();
    if (!status) return std::nullopt;
    constexpr std::array<std::string_view, 5> kBlockClasses{
        "_NSConcreteGlobalBlock", "_NSConcreteStackBlock",
        "_NSConcreteMallocBlock", "_NSConcreteAutoBlock",
        "_NSConcreteFinalizingBlock"};
    if (std::find(kBlockClasses.begin(), kBlockClasses.end(), symbolName) ==
        kBlockClasses.end()) return std::nullopt;
    return reinterpret_cast<uint64_t>(nativeClass(symbolName));
}

std::optional<ObjectiveCMethodResolution> resolveWindowsHostMethod(
    uint64_t receiver, uint64_t selector) {
    if (receiver == 0 || selector == 0) return std::nullopt;
    runtime::ensureRuntimeInitialized();
    if (!detail::isRegisteredSelector(reinterpret_cast<SEL>(selector))) return std::nullopt;
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    const auto sel = reinterpret_cast<runtime::Selector>(selector);
    runtime::Method method = nullptr;
    const auto cls = reinterpret_cast<runtime::Class>(receiver);
    if (state.hostClasses.contains(cls)) {
        method = runtime::class_getClassMethod(cls, sel);
    } else {
        const auto object = reinterpret_cast<runtime::Object>(receiver);
        if (!state.hostObjects.contains(object)) return std::nullopt;
        method = runtime::class_getInstanceMethod(runtime::object_getClass(object), sel);
    }
    if (method == nullptr) return std::nullopt;
    const auto payload = state.guestMethods.find(method);
    if (payload == state.guestMethods.end()) return std::nullopt;
    ObjectiveCMethodResolution result;
    result.implementation = payload->second.implementation;
    result.ownerClass = payload->second.ownerClass;
    result.typeEncoding = payload->second.types;
    result.classMethod = payload->second.classMethod;
    return result;
}

size_t hostObjectStorageSizeLocked(const BridgeState& state,
                                   runtime::Class cls) {
    size_t size = runtime::class_getInstanceSize(cls);
    if (const auto found = state.guestInstanceSizes.find(cls);
        found != state.guestInstanceSizes.end()) {
        size = std::max(size, found->second);
    }
    return size;
}

bool propertySlot(uint64_t object, ptrdiff_t offset, uint64_t*& slot) {
    if (object == 0) return false;
    if (offset < 0) return false;
    runtime::ensureRuntimeInitialized();
    const auto value = reinterpret_cast<runtime::Object>(object);
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    if (!state.hostObjects.contains(value)) return false;
    const auto cls = runtime::object_getClass(value);
    const size_t storageSize = hostObjectStorageSizeLocked(state, cls);
    if (static_cast<size_t>(offset) > storageSize ||
        sizeof(uint64_t) > storageSize - static_cast<size_t>(offset)) {
        return false;
    }
    slot = reinterpret_cast<uint64_t*>(
        reinterpret_cast<uint8_t*>(value) + offset);
    return true;
}

bool getWindowsHostProperty(uint64_t object, uint64_t selector,
                            ptrdiff_t offset, bool atomic, uint64_t& result) {
    if (object == 0) { result = 0; return true; }
    if (!detail::isRegisteredSelector(reinterpret_cast<SEL>(selector))) return false;
    uint64_t* slot = nullptr;
    if (!propertySlot(object, offset, slot)) return false;
    if (atomic && (reinterpret_cast<uintptr_t>(slot) & (alignof(uint64_t) - 1U)) == 0) {
        result = std::atomic_ref<uint64_t>(*slot).load(std::memory_order_acquire);
    } else {
        std::memcpy(&result, slot, sizeof(result));
    }
    return true;
}

bool setWindowsHostPropertyAtomicCopy(uint64_t object, uint64_t selector,
                                      uint64_t propertyValue, ptrdiff_t offset) {
    if (object == 0 || offset < 0) return object == 0;
    runtime::ensureRuntimeInitialized();
    if (!detail::isRegisteredSelector(reinterpret_cast<SEL>(selector))) return false;
    uint64_t* slot = nullptr;
    if (!propertySlot(object, offset, slot)) return false;
    if ((reinterpret_cast<uintptr_t>(slot) & (alignof(uint64_t) - 1U)) == 0) {
        std::atomic_ref<uint64_t>(*slot).store(propertyValue,
                                              std::memory_order_release);
    } else {
        std::memcpy(slot, &propertyValue, sizeof(propertyValue));
    }
    return true;
}

bool retainWindowsHostObject(uint64_t object, uint64_t& result) {
    if (object == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    const auto value = reinterpret_cast<runtime::Object>(object);
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object))) {
            result = object;
            return true;
        }
        if (!state.hostObjects.contains(value)) return false;
    }
    result = reinterpret_cast<uint64_t>(runtime::objc_retain(value));
    return true;
}

bool autoreleaseWindowsHostObject(uint64_t object, uint64_t& result) {
    if (object == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    const auto value = reinterpret_cast<runtime::Object>(object);
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object))) {
            result = object;
            return true;
        }
        if (!state.hostObjects.contains(value)) return false;
    }
    result = reinterpret_cast<uint64_t>(runtime::objc_autorelease(value));
    if (!hostAutoreleasePoolStack.empty()) {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        ++state.autoreleasesByPool[hostAutoreleasePoolStack.back()][value];
    }
    return true;
}

bool retainAutoreleaseWindowsHostObject(uint64_t object, uint64_t& result) {
    if (object == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    const auto value = reinterpret_cast<runtime::Object>(object);
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object))) {
            result = object;
            return true;
        }
        if (!state.hostObjects.contains(value)) return false;
    }
    result = reinterpret_cast<uint64_t>(runtime::objc_retainAutorelease(value));
    return true;
}

bool autoreleaseReturnWindowsHostObject(uint64_t object, uint64_t& result) {
    if (object == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    const auto value = reinterpret_cast<runtime::Object>(object);
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object))) {
            result = object;
            return true;
        }
        if (!state.hostObjects.contains(value)) return false;
    }
    result = reinterpret_cast<uint64_t>(runtime::objc_autoreleaseReturnValue(value));
    return true;
}

uint64_t pushWindowsAutoreleasePool() {
    runtime::ensureRuntimeInitialized();
    const uint64_t pool = reinterpret_cast<uint64_t>(runtime::objc_autoreleasePoolPush());
    hostAutoreleasePoolStack.push_back(pool);
    return pool;
}

void popWindowsAutoreleasePool(uint64_t pool) {
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    {
        std::lock_guard lock(state.mutex);
        state.autoreleasesByPool.erase(pool);
    }
    runtime::objc_autoreleasePoolPop(reinterpret_cast<void*>(pool));
    if (!hostAutoreleasePoolStack.empty() && hostAutoreleasePoolStack.back() == pool)
        hostAutoreleasePoolStack.pop_back();
}

bool setWindowsAssociatedObject(uint64_t object, uint64_t key,
                                uint64_t value, uint64_t policy) {
    if (object == 0 || key == 0) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    {
        std::lock_guard lock(state.mutex);
        const bool objectTracked =
            state.hostClasses.contains(reinterpret_cast<runtime::Class>(object)) ||
            state.hostObjects.contains(reinterpret_cast<runtime::Object>(object));
        const bool valueTracked = value == 0 ||
            state.hostClasses.contains(reinterpret_cast<runtime::Class>(value)) ||
            state.hostObjects.contains(reinterpret_cast<runtime::Object>(value));
        if (!objectTracked || !valueTracked) return false;
    }
    runtime::objc_setAssociatedObject(
        reinterpret_cast<runtime::Object>(object), reinterpret_cast<const void*>(key),
        reinterpret_cast<runtime::Object>(value), static_cast<uintptr_t>(policy));
    return true;
}

bool windowsHostObjectClass(uint64_t object, uint64_t& result) {
    if (object == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object)) ||
        state.hostObjects.contains(reinterpret_cast<runtime::Object>(object))) {
        const auto cls = runtime::object_getClass(
            reinterpret_cast<runtime::Object>(object));
        exposeHostClassObject(cls);
        result = reinterpret_cast<uint64_t>(cls);
        return true;
    }
    return false;
}

bool windowsObjectClassToken(uint64_t object, uint64_t& result) {
    if (object == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object))) {
        const auto meta = runtime::object_getClass(
            reinterpret_cast<runtime::Object>(object));
        exposeHostClassObject(meta);
        result = reinterpret_cast<uint64_t>(meta);
        return true;
    }
    if (state.hostObjects.contains(reinterpret_cast<runtime::Object>(object))) {
        const auto cls = runtime::object_getClass(
            reinterpret_cast<runtime::Object>(object));
        exposeHostClassObject(cls);
        if (const auto guest = state.guestByShadow.find(cls);
            guest != state.guestByShadow.end()) {
            result = guest->second;
        } else {
            result = reinterpret_cast<uint64_t>(cls);
        }
        return true;
    }
    return false;
}

bool windowsObjectOptClassToken(uint64_t object, uint64_t& result) {
    if (object == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object))) {
        result = object;
        return true;
    }
    if (state.shadowByGuest.contains(object)) {
        result = object;
        return true;
    }
    if (state.hostObjects.contains(reinterpret_cast<runtime::Object>(object))) {
        const auto cls = runtime::object_getClass(
            reinterpret_cast<runtime::Object>(object));
        exposeHostClassObject(cls);
        if (const auto guest = state.guestByShadow.find(cls);
            guest != state.guestByShadow.end()) {
            result = guest->second;
        } else {
            result = reinterpret_cast<uint64_t>(cls);
        }
        return true;
    }
    return false;
}

uint64_t retainAutoreleaseReturnWindowsObject(uint64_t object) {
    if (object == 0) return 0;
    runtime::ensureRuntimeInitialized();
    return reinterpret_cast<uint64_t>(runtime::objc_retainAutoreleaseReturnValue(
        reinterpret_cast<runtime::Object>(object)));
}

bool storeWindowsStrongObject(uint64_t location, uint64_t object) {
    if (location == 0) return true;
    runtime::ensureRuntimeInitialized();
    runtime::objc_storeStrong(reinterpret_cast<runtime::Object*>(location),
                              reinterpret_cast<runtime::Object>(object));
    return true;
}

bool storeWindowsWeakObject(uint64_t location, uint64_t object,
                            uint64_t& result) {
    if (location == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    result = reinterpret_cast<uint64_t>(runtime::objc_storeWeak(
        reinterpret_cast<runtime::Object*>(location),
        reinterpret_cast<runtime::Object>(object)));
    return true;
}

bool loadWindowsWeakObject(uint64_t location, uint64_t& result) {
    if (location == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    result = reinterpret_cast<uint64_t>(runtime::objc_loadWeakRetained(
        reinterpret_cast<runtime::Object*>(location)));
    return true;
}

bool destroyWindowsWeakObject(uint64_t location) {
    if (location == 0) return true;
    runtime::ensureRuntimeInitialized();
    runtime::objc_destroyWeak(reinterpret_cast<runtime::Object*>(location));
    return true;
}

bool setWindowsHostPropertyNonatomicCopy(uint64_t object, uint64_t selector,
                                         uint64_t value, ptrdiff_t offset) {
    if (object == 0 || offset < 0) return object == 0;
    runtime::ensureRuntimeInitialized();
    if (!detail::isRegisteredSelector(reinterpret_cast<SEL>(selector))) return false;
    uint64_t* slot = nullptr;
    if (!propertySlot(object, offset, slot)) return false;
    std::memcpy(slot, &value, sizeof(value));
    return true;
}

void* copyWindowsBlock(const void* block) {
    if (block == nullptr) return nullptr;
    runtime::ensureRuntimeInitialized();
    void* copied = runtime::_Block_copy(block);
    if (std::getenv("MOSAIC_TRACE_BLOCK") != nullptr) {
        std::fprintf(stderr, "[MosaicHostBlock] copy src=%p dst=%p\n", block, copied);
        std::fflush(stderr);
    }
    return copied;
}

void releaseWindowsBlock(const void* block) {
    if (block == nullptr) return;
    runtime::ensureRuntimeInitialized();
    runtime::_Block_release(block);
}

void assignWindowsBlockObject(void* destination, const void* object, int flags) {
    if (destination == nullptr) return;
    runtime::ensureRuntimeInitialized();
    runtime::_Block_object_assign(destination, object, flags);
}

void disposeWindowsBlockObject(const void* object, int flags) {
    if (object == nullptr) return;
    runtime::ensureRuntimeInitialized();
    runtime::_Block_object_dispose(object, flags);
}

bool windowsHostObjectIsKindOfClass(uint64_t object, uint64_t cls) {
    if (object == 0 || cls == 0) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    runtime::Class target = nullptr;
    if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(cls))) {
        target = reinterpret_cast<runtime::Class>(cls);
    } else if (const auto guest = state.shadowByGuest.find(cls);
               guest != state.shadowByGuest.end()) {
        target = guest->second;
    }
    if (target == nullptr) return false;
    if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object))) return false;
    runtime::Class current = runtime::object_getClass(
        reinterpret_cast<runtime::Object>(object));
    while (current != nullptr) {
        if (current == target) return true;
        current = runtime::class_getSuperclass(current);
    }
    return false;
}

bool windowsHostClassSuperclass(uint64_t cls, uint64_t& result) {
    if (cls == 0) { result = 0; return true; }
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    const auto value = reinterpret_cast<runtime::Class>(cls);
    if (!state.hostClasses.contains(value)) return false;
    const auto superclass = runtime::class_getSuperclass(value);
    exposeHostClassObject(superclass);
    result = reinterpret_cast<uint64_t>(superclass);
    return true;
}

bool windowsRuntimeClassName(uint64_t cls, std::string& result) {
    if (cls == 0) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    runtime::Class runtimeClass = nullptr;
    const auto hostClass = reinterpret_cast<runtime::Class>(cls);
    if (state.hostClasses.contains(hostClass)) {
        runtimeClass = hostClass;
    } else if (const auto guest = state.shadowByGuest.find(cls);
               guest != state.shadowByGuest.end()) {
        runtimeClass = guest->second;
    } else if (state.guestByShadow.contains(hostClass)) {
        runtimeClass = hostClass;
    }
    if (runtimeClass == nullptr) return false;
    const char* name = runtime::class_getName(runtimeClass);
    if (name == nullptr) return false;
    result = name;
    return true;
}

bool windowsClassImagePath(uint64_t cls, std::string& result) {
    if (cls == 0) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    uint64_t guestToken = cls;
    if (!state.shadowByGuest.contains(cls)) {
        if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(cls))) {
            return false;
        }
        if (const auto guest = state.guestByShadow.find(
                reinterpret_cast<runtime::Class>(cls));
            guest != state.guestByShadow.end()) {
            guestToken = guest->second;
        }
    }
    const auto found = state.classImagePaths.find(guestToken);
    if (found == state.classImagePaths.end()) return false;
    result = found->second;
    return true;
}

std::vector<uint64_t> windowsRuntimeClasses() {
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    std::vector<uint64_t> classes;
    classes.reserve(state.hostClasses.size() + state.shadowByGuest.size());
    for (const auto cls : state.hostClasses) {
        if (cls != nullptr) classes.push_back(reinterpret_cast<uint64_t>(cls));
    }
    for (const auto& entry : state.shadowByGuest) {
        if (entry.first != 0) classes.push_back(entry.first);
    }
    return classes;
}

bool windowsRuntimeClassConformsToProtocol(uint64_t cls, uint64_t protocol) {
    if (cls == 0 || protocol == 0) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    runtime::Class runtimeClass = nullptr;
    const auto hostClass = reinterpret_cast<runtime::Class>(cls);
    if (state.hostClasses.contains(hostClass)) {
        runtimeClass = hostClass;
    } else if (const auto guest = state.shadowByGuest.find(cls);
               guest != state.shadowByGuest.end()) {
        runtimeClass = guest->second;
    } else if (state.guestByShadow.contains(hostClass)) {
        runtimeClass = hostClass;
    }
    if (runtimeClass == nullptr) return false;
    return runtime::class_conformsToProtocol(
        runtimeClass, reinterpret_cast<runtime::Protocol*>(protocol));
}

std::optional<uint64_t> windowsSuperclassToken(uint64_t cls) {
    if (cls == 0) return std::nullopt;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    const auto hostClass = reinterpret_cast<runtime::Class>(cls);
    if (state.hostClasses.contains(hostClass)) {
        const auto superclass = runtime::class_getSuperclass(hostClass);
        exposeHostClassObject(superclass);
        return superclass == nullptr ? uint64_t{0}
                                     : reinterpret_cast<uint64_t>(superclass);
    }
    runtime::Class shadowClass = nullptr;
    if (const auto shadow = state.shadowByGuest.find(cls);
        shadow != state.shadowByGuest.end()) {
        shadowClass = shadow->second;
    } else if (state.guestByShadow.contains(hostClass)) {
        shadowClass = hostClass;
    }
    if (shadowClass == nullptr) return std::nullopt;
    const auto superclass = runtime::class_getSuperclass(shadowClass);
    if (superclass == nullptr) return uint64_t{0};
    if (const auto guest = state.guestByShadow.find(superclass);
        guest != state.guestByShadow.end()) {
        return guest->second;
    }
    exposeHostClassObject(superclass);
    return reinterpret_cast<uint64_t>(superclass);
}

bool releaseWindowsHostObject(uint64_t object) {
    if (object == 0) return true;
    runtime::ensureRuntimeInitialized();
    const auto value = reinterpret_cast<runtime::Object>(object);
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object))) return true;
    return state.hostObjects.contains(value);
}

bool handleWindowsEnumerationMutation(uint64_t object) {
    if (object == 0) return false;
    runtime::ensureRuntimeInitialized();
    const auto value = reinterpret_cast<runtime::Object>(object);
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (!state.hostObjects.contains(value)) return false;
    }
    runtime::objc_enumerationMutation(value);
    return true;
}

namespace {

void addProtocolMethods(runtime::Protocol* protocol,
                        const std::vector<detail::MethodDescriptor>& methods,
                        int required, int instance, ObjectiveCImageInfo& info) {
    for (const auto& method : methods) {
        runtime::protocol_addMethodDescription(
            protocol, reinterpret_cast<runtime::Selector>(method.selector),
            method.types.c_str(), required, instance);
        ++info.protocolMethodsRegistered;
    }
}

core::Status rewriteProtocolPointerList(
    loader::MappedImage& image, uint64_t listAddress,
    const std::unordered_map<uint64_t, runtime::Protocol*>& replacements) {
    if (listAddress == 0) return core::Status::ok();
    std::vector<uint64_t> pointers;
    auto status = detail::parsePointerList(
        image, listAddress, pointers, "Objective-C protocol reference list");
    if (!status) return status;
    size_t listOffset = 0;
    status = detail::runtimeOffset(
        image, listAddress,
        sizeof(uint64_t) + pointers.size() * sizeof(uint64_t), listOffset,
        "Objective-C protocol reference list");
    if (!status) return status;
    for (size_t index = 0; index < pointers.size(); ++index) {
        if (const auto replacement = replacements.find(pointers[index]);
            replacement != replacements.end()) {
            detail::writeLittle64(
                image.mutableBytesForRelocation(),
                listOffset + sizeof(uint64_t) + index * sizeof(uint64_t),
                reinterpret_cast<uint64_t>(replacement->second));
        }
    }
    return core::Status::ok();
}

core::Status classProtocolListAddress(const loader::MappedImage& image,
                                      uint64_t classAddress, uint64_t& out) {
    size_t classOffset = 0;
    auto status = detail::runtimeOffset(image, classAddress,
                                        detail::kClassObjectSize, classOffset,
                                        "Objective-C class object");
    if (!status) return status;
    const uint64_t dataAddress =
        detail::readLittle64(image.bytes(), classOffset + detail::kClassDataOffset) &
        detail::kClassDataPointerMask;
    size_t roOffset = 0;
    status = detail::runtimeOffset(image, dataAddress, detail::kClassROSize,
                                   roOffset, "Objective-C class metadata");
    if (!status) return status;
    out = detail::readLittle64(image.bytes(), roOffset + 40);
    return core::Status::ok();
}

core::Status rewriteProtocolReferences(
    loader::MappedImage& image,
    const std::vector<detail::ClassDescriptor>& classes,
    const std::vector<detail::CategoryDescriptor>& categories,
    const std::vector<detail::ProtocolDescriptor>& protocols,
    const std::unordered_map<uint64_t, runtime::Protocol*>& replacements) {
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_protolist" &&
                section.name != "__objc_protorefs") {
                continue;
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value() ||
                section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "Objective-C protocol section is invalid");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t);
                 ++index) {
                const size_t pointerOffset =
                    *sectionOffset + index * sizeof(uint64_t);
                const uint64_t original =
                    detail::readLittle64(image.bytes(), pointerOffset);
                if (const auto replacement = replacements.find(original);
                    replacement != replacements.end()) {
                    detail::writeLittle64(
                        image.mutableBytesForRelocation(), pointerOffset,
                        reinterpret_cast<uint64_t>(replacement->second));
                }
            }
        }
    }
    for (const auto& descriptor : protocols) {
        auto status = rewriteProtocolPointerList(
            image, descriptor.adoptedProtocolList, replacements);
        if (!status) return status;
    }
    for (const auto& descriptor : classes) {
        uint64_t protocolList = 0;
        auto status =
            classProtocolListAddress(image, descriptor.address, protocolList);
        if (!status) return status;
        status = rewriteProtocolPointerList(image, protocolList, replacements);
        if (!status) return status;
        size_t classOffset = 0;
        status = detail::runtimeOffset(image, descriptor.address,
                                       detail::kClassObjectSize, classOffset,
                                       "Objective-C class object");
        if (!status) return status;
        const uint64_t metaClass =
            detail::readLittle64(image.bytes(), classOffset);
        status =
            classProtocolListAddress(image, metaClass, protocolList);
        if (!status) return status;
        status = rewriteProtocolPointerList(image, protocolList, replacements);
        if (!status) return status;
    }
    for (const auto& descriptor : categories) {
        auto status = rewriteProtocolPointerList(
            image, descriptor.protocolList, replacements);
        if (!status) return status;
    }
    return core::Status::ok();
}

core::Status registerProtocols(
    loader::MappedImage& image,
    const std::vector<detail::ClassDescriptor>& classes,
    const std::vector<detail::CategoryDescriptor>& categories,
    const std::vector<detail::ProtocolDescriptor>& protocols,
    ObjectiveCImageInfo& info) {
    struct Registration {
        runtime::Protocol* protocol = nullptr;
        bool registered = false;
        bool newlyAllocated = false;
    };
    std::unordered_map<uint64_t, Registration> registrations;
    std::unordered_map<uint64_t, runtime::Protocol*> replacements;
    for (const auto& descriptor : protocols) {
        runtime::Protocol* protocol = runtime::objc_getProtocol(descriptor.name.c_str());
        const bool existing = protocol != nullptr;
        if (!existing) {
            protocol = runtime::objc_allocateProtocol(descriptor.name.c_str());
        }
        if (protocol == nullptr) {
            return core::Status::error(
                core::StatusCode::InternalError,
                "Objective-C runtime could not allocate a guest protocol");
        }
        registrations.emplace(descriptor.address,
                              Registration{protocol, existing, !existing});
        replacements.emplace(descriptor.address, protocol);
    }
    size_t remaining = static_cast<size_t>(std::count_if(
        registrations.begin(), registrations.end(), [](const auto& entry) {
            return entry.second.newlyAllocated;
        }));
    while (remaining > 0) {
        bool madeProgress = false;
        for (const auto& descriptor : protocols) {
            auto& registration = registrations.at(descriptor.address);
            if (registration.registered) continue;
            bool dependenciesReady = true;
            for (const uint64_t adopted : descriptor.adoptedProtocols) {
                if (const auto dependency = registrations.find(adopted);
                    dependency != registrations.end() &&
                    !dependency->second.registered) {
                    dependenciesReady = false;
                    break;
                }
            }
            if (!dependenciesReady) continue;
            for (const uint64_t adopted : descriptor.adoptedProtocols) {
                runtime::Protocol* adoptedProtocol = nullptr;
                if (const auto dependency = registrations.find(adopted);
                    dependency != registrations.end()) {
                    adoptedProtocol = dependency->second.protocol;
                } else {
                    adoptedProtocol =
                        reinterpret_cast<runtime::Protocol*>(adopted);
                }
                if (adoptedProtocol == nullptr) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "Objective-C adopted protocol is unavailable");
                }
                runtime::protocol_addProtocol(registration.protocol,
                                              adoptedProtocol);
            }
            addProtocolMethods(registration.protocol,
                               descriptor.requiredInstanceMethods, 1, 1, info);
            addProtocolMethods(registration.protocol,
                               descriptor.requiredClassMethods, 1, 0, info);
            addProtocolMethods(registration.protocol,
                               descriptor.optionalInstanceMethods, 0, 1, info);
            addProtocolMethods(registration.protocol,
                               descriptor.optionalClassMethods, 0, 0, info);
            runtime::objc_registerProtocol(registration.protocol);
            registration.registered = true;
            ++info.protocolsRegistered;
            --remaining;
            madeProgress = true;
        }
        if (!madeProgress) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "Objective-C protocol dependency graph cannot be resolved");
        }
    }
    return rewriteProtocolReferences(image, classes, categories, protocols,
                                     replacements);
}

}  // namespace

core::Status prepareImage(loader::MappedImage& image, ObjectiveCImageInfo& out) {
    runtime::ensureRuntimeInitialized();
    ObjectiveCImageInfo prepared;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_selrefs") continue;
            if (section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C selector section has a partial pointer");
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C selector section is outside guest memory");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                const size_t pointerOffset = *sectionOffset + index * sizeof(uint64_t);
                const uint64_t stringAddress = detail::readLittle64(image.bytes(), pointerOffset);
                if (stringAddress == 0) continue;
                std::string name;
                auto status = detail::guestString(image, stringAddress, name,
                                                  "Objective-C selector name");
                if (!status) return status;
                const uint64_t selector = internSelector(name);
                detail::writeLittle64(image.mutableBytesForRelocation(), pointerOffset, selector);
                ++prepared.selectorsRegistered;
            }
        }
    }
    std::vector<detail::ClassDescriptor> classes;
    auto status = detail::collectClasses(image, classes);
    if (!status) return status;
    std::vector<detail::CategoryDescriptor> categories;
    status = detail::collectCategories(image, categories);
    if (!status) return status;
    std::vector<detail::ProtocolDescriptor> protocols;
    status = detail::collectProtocols(image, protocols);
    if (!status) return status;
    status = registerProtocols(image, classes, categories, protocols, prepared);
    if (!status) return status;
    out = prepared;
    return core::Status::ok();
}

core::Status registerImage(const loader::MappedImage& image, ObjectiveCImageInfo& info) {
    runtime::ensureRuntimeInitialized();

    std::vector<detail::ClassDescriptor> classes;
    auto status = detail::collectClasses(image, classes);
    if (!status) return status;

    std::vector<detail::CategoryDescriptor> categories;
    status = detail::collectCategories(image, categories);
    if (!status) return status;

    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    for (const auto& descriptor : classes) {
        if (descriptor.address != 0) {
            state.classImagePaths.insert_or_assign(descriptor.address,
                                                   image.info().path);
        }
        if (descriptor.metaClassAddress != 0) {
            state.classImagePaths.insert_or_assign(
                descriptor.metaClassAddress, image.info().path);
        }
    }
    std::vector<bool> completed(classes.size(), false);
    size_t remaining = classes.size();
    while (remaining > 0) {
        bool madeProgress = false;
        for (size_t index = 0; index < classes.size(); ++index) {
            if (completed[index]) continue;
            bool registered = false;
            status = registerClass(state, classes[index], info, registered);
            if (!status) return status;
            if (!registered) continue;
            completed[index] = true;
            --remaining;
            madeProgress = true;
        }
        if (!madeProgress) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "Objective-C guest superclass is not registered in libobjc2");
        }
    }

    for (const auto& category : categories) {
        bool installed = false;
        status = tryInstallCategory(state, category, &info, installed);
        if (!status) return status;
        if (!installed) state.pendingCategories.push_back(category);
    }
    return applyPendingCategories(state, &info);
}

namespace {

// Runtime hooks installed by the Swift runtime. Their bodies live in guest
// arm64 images, so the host bridge can only retain them until a translated
// invocation path exists. Lookups still use the libobjc2 tables.
std::mutex gObjectiveCRuntimeHookMutex;
uint64_t gGetClassHook = 0;
uint64_t gGetImageNameHook = 0;
uint64_t gLazyClassNamerHook = 0;
std::vector<uint64_t> gLoadImageFunctions;

uint8_t* writableRuntimeGuestBytes(exec::AArch64GuestServiceCallFrame& frame,
                                   uint64_t address, size_t length) noexcept {
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Write) ||
            address < region.guestBase) continue;
        const uint64_t offset = address - region.guestBase;
        if (offset > region.size || length > region.size - static_cast<size_t>(offset)) {
            continue;
        }
        return region.hostBase + static_cast<size_t>(offset);
    }
    return nullptr;
}

core::Status writeHookOutValue(exec::AArch64GuestServiceCallFrame& frame,
                               uint64_t address, uint64_t value) {
    if (address == 0) return core::Status::ok();
    auto* bytes = writableRuntimeGuestBytes(frame, address, sizeof(value));
    if (bytes == nullptr) {
        return core::Status::error(
            core::StatusCode::InvalidFormat,
            "Objective-C runtime hook out-parameter is outside writable guest memory");
    }
    std::memcpy(bytes, &value, sizeof(value));
    return core::Status::ok();
}

bool readableRuntimeGuestBytes(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t address, void* out,
    size_t length) noexcept {
    if (out == nullptr || length == 0) return false;
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Read) ||
            address < region.guestBase) continue;
        const uint64_t offset = address - region.guestBase;
        if (offset > region.size || length > region.size - static_cast<size_t>(offset)) {
            continue;
        }
        std::memcpy(out, region.hostBase + static_cast<size_t>(offset), length);
        return true;
    }
    return false;
}

bool readRuntimeGuestU32(exec::AArch64GuestServiceCallFrame& frame,
                         uint64_t address, uint32_t& value) noexcept {
    return readableRuntimeGuestBytes(frame, address, &value, sizeof(value));
}

bool readRuntimeGuestU64(exec::AArch64GuestServiceCallFrame& frame,
                         uint64_t address, uint64_t& value) noexcept {
    return readableRuntimeGuestBytes(frame, address, &value, sizeof(value));
}

bool writeRuntimeGuestU32(exec::AArch64GuestServiceCallFrame& frame,
                          uint64_t address, uint32_t value) noexcept {
    auto* bytes = writableRuntimeGuestBytes(frame, address, sizeof(value));
    if (bytes == nullptr) return false;
    std::memcpy(bytes, &value, sizeof(value));
    return true;
}

bool writeRuntimeGuestU64(exec::AArch64GuestServiceCallFrame& frame,
                          uint64_t address, uint64_t value) noexcept {
    auto* bytes = writableRuntimeGuestBytes(frame, address, sizeof(value));
    if (bytes == nullptr) return false;
    std::memcpy(bytes, &value, sizeof(value));
    return true;
}

core::Status realizeGuestSwiftClass(exec::AArch64GuestServiceCallFrame& frame,
                                    uint64_t cls) {
    if (cls == 0) return core::Status::ok();
    // Replicates the Objective-C runtime's reconcileInstanceVariables /
    // moveIvars behavior for statically emitted Swift class metadata whose
    // layout starts at zero because an ObjC ancestor or resilient field made
    // the static start unknown. Guest field-offset globals must be slid by
    // the superclass instance size before guest code accesses the fields.
    uint64_t supercls = 0;
    uint64_t data = 0;
    if (!readRuntimeGuestU64(frame, cls + 0x8, supercls) ||
        !readRuntimeGuestU64(frame, cls + 0x20, data)) {
        return core::Status::ok();
    }
    const uint64_t ro = data & ~uint64_t{7};
    if (ro == 0) return core::Status::ok();
    uint32_t instanceStart = 0;
    uint32_t instanceSize = 0;
    if (!readRuntimeGuestU32(frame, ro + 4, instanceStart) ||
        !readRuntimeGuestU32(frame, ro + 8, instanceSize)) {
        return core::Status::ok();
    }

    uint32_t superSize = 0;
    if (supercls != 0) {
        bool hostSuper = false;
        {
            auto& state = bridgeState();
            std::lock_guard lock(state.mutex);
            const auto hostClass = reinterpret_cast<runtime::Class>(supercls);
            if (state.hostClasses.contains(hostClass)) {
                superSize = static_cast<uint32_t>(
                    runtime::class_getInstanceSize(hostClass));
                hostSuper = true;
            }
        }
        if (!hostSuper) {
            uint64_t superData = 0;
            if (readRuntimeGuestU64(frame, supercls + 0x20, superData)) {
                const uint64_t superRO = superData & ~uint64_t{7};
                (void)readRuntimeGuestU32(frame, superRO + 8, superSize);
            }
        }
    }

    uint32_t newInstanceSize = instanceSize;
    if (superSize > instanceStart) {
        uint32_t diff = superSize - instanceStart;
        uint64_t ivars = 0;
        (void)readRuntimeGuestU64(frame, ro + 0x30, ivars);
        uint32_t entrySize = 0;
        uint32_t count = 0;
        if (ivars != 0 &&
            readRuntimeGuestU32(frame, ivars, entrySize) &&
            readRuntimeGuestU32(frame, ivars + 4, count) &&
            entrySize >= 32 && count < 0x10000) {
            uint32_t maxAlignment = 1;
            for (uint32_t i = 0; i < count; ++i) {
                const uint64_t entry = ivars + 8 + static_cast<uint64_t>(i) * entrySize;
                uint64_t offsetPtr = 0;
                if (!readRuntimeGuestU64(frame, entry, offsetPtr) || offsetPtr == 0) {
                    continue;
                }
                uint32_t alignRaw = 0;
                if (!readRuntimeGuestU32(frame, entry + 24, alignRaw)) continue;
                uint32_t alignment = alignRaw >= 31 ? 8U : (1U << alignRaw);
                if (alignment > maxAlignment) maxAlignment = alignment;
            }
            const uint32_t alignMask = maxAlignment - 1;
            diff = (diff + alignMask) & ~alignMask;
            for (uint32_t i = 0; i < count; ++i) {
                const uint64_t entry = ivars + 8 + static_cast<uint64_t>(i) * entrySize;
                uint64_t offsetPtr = 0;
                if (!readRuntimeGuestU64(frame, entry, offsetPtr) || offsetPtr == 0) {
                    continue;
                }
                uint64_t offset = 0;
                if (readRuntimeGuestU64(frame, offsetPtr, offset)) {
                    (void)writeRuntimeGuestU64(frame, offsetPtr, offset + diff);
                }
            }
        }
        (void)writeRuntimeGuestU32(frame, ro + 4, instanceStart + diff);
        (void)writeRuntimeGuestU32(frame, ro + 8, instanceSize + diff);
        newInstanceSize = instanceSize + diff;
        if (std::getenv("MOSAIC_TRACE_SUPER") != nullptr) {
            std::fprintf(stderr,
                         "[MosaicRealize] cls=0x%llx super=0x%llx superSize=%u start=%u size=%u diff=%u newSize=%u\n",
                         static_cast<unsigned long long>(cls),
                         static_cast<unsigned long long>(supercls), superSize,
                         instanceStart, instanceSize, diff, newInstanceSize);
            std::fflush(stderr);
        }
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (const auto shadow = state.shadowByGuest.find(cls);
            shadow != state.shadowByGuest.end()) {
            state.guestInstanceSizes.insert_or_assign(
                shadow->second, static_cast<size_t>(newInstanceSize));
        }
    }
    return core::Status::ok();
}

core::Status installGuestRuntimeHook(exec::AArch64GuestServiceCallFrame& frame,
                                     uint64_t& hookSlot) {
    std::lock_guard lock(gObjectiveCRuntimeHookMutex);
    auto status = writeHookOutValue(frame, frame.generalPurpose[1], hookSlot);
    if (!status) return status;
    hookSlot = frame.generalPurpose[0];
    frame.generalPurpose[0] = 0;
    return core::Status::ok();
}

bool isObjectiveCRuntimeSymbol(std::string_view symbol) {
    static constexpr std::string_view kSymbols[] = {
        "class_conformsToProtocol",
        "class_copyIvarList",
        "class_createInstance",
        "class_getClassMethod",
        "class_getInstanceMethod",
        "class_getInstanceSize",
        "class_getMethodImplementation",
        "class_getName",
        "class_isMetaClass",
        "class_respondsToSelector",
        "class_setSuperclass",
        "class_addProtocol",
        "ivar_getOffset",
        "method_getImplementation",
        "method_exchangeImplementations",
        "objc_copyWeak",
        "objc_getAssociatedObject",
        "objc_getClass",
        "objc_getProtocol",
        "objc_initWeak",
        "objc_lookUpClass",
        "objc_moveWeak",
        "objc_sync_enter",
        "objc_sync_exit",
        "object_dispose",
        "object_setClass",
        "protocol_conformsToProtocol",
        "protocol_getName",
        "sel_getName",
        "sel_isEqual",
        "sel_registerName",
        "objc_retainBlock",
        "objc_readClassPair",
        "_objc_realizeClassFromSwift",
        "_objc_rootAutorelease",
        "objc_constructInstance",
        "objc_destructInstance",
        "objc_setHook_getClass",
        "objc_setHook_getImageName",
        "objc_setHook_lazyClassNamer",
        "objc_addLoadImageFunc",
    };
    for (const auto candidate : kSymbols) {
        if (candidate == symbol) return true;
    }
    return false;
}

bool objectiveCRuntimeSymbolTakesCString(std::string_view symbol) {
    return symbol == "objc_getClass" || symbol == "objc_lookUpClass" ||
           symbol == "objc_getProtocol" || symbol == "sel_registerName";
}

}  // namespace

void addWindowsLoadImageFunction(uint64_t callback) {
    if (callback == 0) return;
    std::lock_guard lock(gObjectiveCRuntimeHookMutex);
    if (std::find(gLoadImageFunctions.begin(), gLoadImageFunctions.end(),
                  callback) == gLoadImageFunctions.end()) {
        gLoadImageFunctions.push_back(callback);
    }
}

std::vector<uint64_t> windowsLoadImageFunctions() {
    std::lock_guard lock(gObjectiveCRuntimeHookMutex);
    return gLoadImageFunctions;
}

bool isWindowsObjCRuntimeSymbol(std::string_view symbolName) {
    return isObjectiveCRuntimeSymbol(symbolName);
}

bool windowsObjCRuntimeSymbolTakesString(std::string_view symbolName) {
    return objectiveCRuntimeSymbolTakesCString(symbolName);
}

bool windowsObjCRuntimeSymbolReturnsString(std::string_view symbolName) {
    return symbolName == "class_getName" || symbolName == "sel_getName" ||
           symbolName == "protocol_getName";
}

core::Status dispatchWindowsObjCRuntimeSymbol(
    std::string_view symbolName, exec::AArch64GuestServiceCallFrame& frame,
    const std::string& stringArgument, std::string& stringResult) {
    runtime::ensureRuntimeInitialized();
    auto& x = frame.generalPurpose;
    stringResult.clear();

    // Functions that return a C string copy it into the provider's
    // guest-readable arena; libobjc2's own string tables are host-only.
    if (symbolName == "class_getName") {
        if (x[0] == 0) {
            stringResult = "nil";
            return core::Status::ok();
        }
        std::string name;
        if (windowsRuntimeClassName(x[0], name)) {
            stringResult = std::move(name);
            return core::Status::ok();
        }
        const char* raw = runtime::class_getName(reinterpret_cast<runtime::Class>(x[0]));
        if (raw != nullptr) stringResult = raw;
        return core::Status::ok();
    }
    if (symbolName == "sel_getName") {
        const char* raw = runtime::sel_getName(
            reinterpret_cast<runtime::Selector>(x[0]));
        if (raw != nullptr) stringResult = raw;
        return core::Status::ok();
    }
    if (symbolName == "protocol_getName") {
        const char* raw = runtime::protocol_getName(
            reinterpret_cast<runtime::Protocol*>(x[0]));
        if (raw != nullptr) stringResult = raw;
        return core::Status::ok();
    }

    if (symbolName == "objc_getClass" || symbolName == "objc_lookUpClass") {
        const runtime::Class cls = symbolName == "objc_getClass"
            ? reinterpret_cast<runtime::Class>(
                  runtime::objc_getClass(stringArgument.c_str()))
            : reinterpret_cast<runtime::Class>(
                  runtime::objc_lookUpClass(stringArgument.c_str()));
        exposeHostClassPair(cls);
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        const auto guest = state.guestByShadow.find(cls);
        x[0] = guest == state.guestByShadow.end()
            ? reinterpret_cast<uint64_t>(cls) : guest->second;
        return core::Status::ok();
    }
    if (symbolName == "objc_getProtocol") {
        x[0] = reinterpret_cast<uint64_t>(
            runtime::objc_getProtocol(stringArgument.c_str()));
        return core::Status::ok();
    }
    if (symbolName == "sel_registerName") {
        x[0] = reinterpret_cast<uint64_t>(
            runtime::sel_registerName(stringArgument.c_str()));
        return core::Status::ok();
    }

    if (symbolName == "class_conformsToProtocol") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? static_cast<uint64_t>(runtime::class_conformsToProtocol(
                  reinterpret_cast<runtime::Class>(x[0]),
                  reinterpret_cast<runtime::Protocol*>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "class_copyIvarList") {
        if (x[0] == 0) {
            if (x[1] != 0) {
                auto* count = writableRuntimeGuestBytes(frame, x[1], sizeof(unsigned int));
                if (count != nullptr) {
                    unsigned int zero = 0;
                    std::memcpy(count, &zero, sizeof(zero));
                }
            }
            x[0] = 0;
            return core::Status::ok();
        }
        x[0] = reinterpret_cast<uint64_t>(runtime::class_copyIvarList(
            reinterpret_cast<runtime::Class>(x[0]),
            reinterpret_cast<unsigned int*>(x[1])));
        return core::Status::ok();
    }
    if (symbolName == "class_createInstance") {
        if (x[0] == 0) {
            x[0] = 0;
            return core::Status::ok();
        }
        runtime::Class cls = nullptr;
        {
            auto& state = bridgeState();
            std::lock_guard lock(state.mutex);
            const auto host = reinterpret_cast<runtime::Class>(x[0]);
            if (state.hostClasses.contains(host)) {
                cls = host;
            } else if (const auto guest = state.shadowByGuest.find(x[0]);
                       guest != state.shadowByGuest.end()) {
                cls = guest->second;
            }
        }
        if (cls == nullptr) {
            x[0] = 0;
            return core::Status::error(
                core::StatusCode::InvalidArgument,
                "class_createInstance class is not tracked");
        }
        runtime::Object object =
            createHostInstance(cls, static_cast<size_t>(x[1]));
        x[0] = reinterpret_cast<uint64_t>(object);
        return core::Status::ok();
    }
    if (symbolName == "class_getClassMethod") {
        runtime::Class cls = nullptr;
        if (x[0] != 0) {
            auto& state = bridgeState();
            std::lock_guard lock(state.mutex);
            cls = runtimeClassFromToken(state, x[0]);
        }
        x[0] = (cls != nullptr && x[1] != 0)
            ? reinterpret_cast<uint64_t>(runtime::class_getClassMethod(
                  cls, reinterpret_cast<runtime::Selector>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "class_getInstanceSize") {
        if (x[0] == 0) {
            x[0] = 0;
            return core::Status::ok();
        }
        auto& state = bridgeState();
        size_t size = 0;
        {
            std::lock_guard lock(state.mutex);
            if (const auto cls = runtimeClassFromToken(state, x[0]); cls != nullptr) {
                size = runtime::class_getInstanceSize(cls);
                if (const auto declared = state.guestInstanceSizes.find(cls);
                    declared != state.guestInstanceSizes.end()) {
                    size = std::max(size, declared->second);
                }
            }
        }
        x[0] = static_cast<uint64_t>(size);
        return core::Status::ok();
    }
    if (symbolName == "class_getMethodImplementation") {
        uint64_t result = 0;
        if (x[0] != 0 && x[1] != 0) {
            auto& state = bridgeState();
            runtime::Class cls = nullptr;
            {
                std::lock_guard lock(state.mutex);
                cls = runtimeClassFromToken(state, x[0]);
            }
            const auto method = cls == nullptr ? nullptr
                : runtime::class_getInstanceMethod(
                      cls, reinterpret_cast<runtime::Selector>(x[1]));
            if (method != nullptr) {
                std::lock_guard lock(state.mutex);
                if (const auto payload = state.guestMethods.find(method);
                    payload != state.guestMethods.end()) {
                    result = payload->second.implementation;
                } else {
                    result = reinterpret_cast<uint64_t>(
                        runtime::method_getImplementation(method));
                }
            }
        }
        x[0] = result;
        return core::Status::ok();
    }
    if (symbolName == "class_isMetaClass") {
        x[0] = x[0] == 0
            ? 0
            : static_cast<uint64_t>(runtime::class_isMetaClass(
                  reinterpret_cast<runtime::Class>(x[0])));
        return core::Status::ok();
    }
    if (symbolName == "class_respondsToSelector") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? static_cast<uint64_t>(runtime::class_respondsToSelector(
                  reinterpret_cast<runtime::Class>(x[0]),
                  reinterpret_cast<runtime::Selector>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "class_setSuperclass") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? reinterpret_cast<uint64_t>(runtime::class_setSuperclass(
                  reinterpret_cast<runtime::Class>(x[0]),
                  reinterpret_cast<runtime::Class>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "class_addProtocol") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? static_cast<uint64_t>(runtime::class_addProtocol(
                  reinterpret_cast<runtime::Class>(x[0]),
                  reinterpret_cast<runtime::Protocol*>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "ivar_getOffset") {
        x[0] = x[0] == 0
            ? 0
            : static_cast<uint64_t>(runtime::ivar_getOffset(
                  reinterpret_cast<runtime::Ivar>(x[0])));
        return core::Status::ok();
    }
    if (symbolName == "method_getImplementation") {
        if (x[0] == 0) {
            x[0] = 0;
            return core::Status::ok();
        }
        const auto method = reinterpret_cast<runtime::Method>(x[0]);
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (const auto payload = state.guestMethods.find(method);
            payload != state.guestMethods.end()) {
            x[0] = payload->second.implementation;
        } else {
            x[0] = reinterpret_cast<uint64_t>(runtime::method_getImplementation(method));
        }
        return core::Status::ok();
    }
    if (symbolName == "class_getInstanceMethod") {
        runtime::Class cls = nullptr;
        if (x[0] != 0) {
            auto& state = bridgeState();
            std::lock_guard lock(state.mutex);
            cls = runtimeClassFromToken(state, x[0]);
        }
        x[0] = (cls != nullptr && x[1] != 0)
            ? reinterpret_cast<uint64_t>(runtime::class_getInstanceMethod(
                  cls, reinterpret_cast<runtime::Selector>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "method_exchangeImplementations") {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        const auto first = state.guestMethods.find(
            reinterpret_cast<runtime::Method>(x[0]));
        const auto second = state.guestMethods.find(
            reinterpret_cast<runtime::Method>(x[1]));
        if (first == state.guestMethods.end() ||
            second == state.guestMethods.end()) {
            // libobjc2 swaps the published IMP, which is the same trampoline
            // for every guest method here. Swapping the guest payload is the
            // only representation that changes behaviour, and it exists only
            // for methods registered from a guest image.
            return core::Status::error(
                core::StatusCode::Unsupported,
                "method_exchangeImplementations requires two guest-registered "
                "methods");
        }
        const uint64_t implementation = first->second.implementation;
        first->second.implementation = second->second.implementation;
        second->second.implementation = implementation;
        return core::Status::ok();
    }
    if (symbolName == "objc_getAssociatedObject") {
        x[0] = x[0] == 0
            ? 0
            : reinterpret_cast<uint64_t>(runtime::objc_getAssociatedObject(
                  reinterpret_cast<runtime::Object>(x[0]),
                  reinterpret_cast<const void*>(x[1])));
        return core::Status::ok();
    }
    if (symbolName == "objc_copyWeak") {
        if (x[0] != 0 && x[1] != 0) {
            runtime::objc_copyWeak(
                reinterpret_cast<runtime::Object*>(x[0]),
                reinterpret_cast<runtime::Object*>(x[1]));
        }
        x[0] = 0;
        return core::Status::ok();
    }
    if (symbolName == "objc_initWeak") {
        x[0] = x[0] == 0
            ? 0
            : reinterpret_cast<uint64_t>(runtime::objc_initWeak(
                  reinterpret_cast<runtime::Object*>(x[0]),
                  reinterpret_cast<runtime::Object>(x[1])));
        return core::Status::ok();
    }
    if (symbolName == "objc_moveWeak") {
        if (x[0] != 0 && x[1] != 0) {
            runtime::objc_moveWeak(
                reinterpret_cast<runtime::Object*>(x[0]),
                reinterpret_cast<runtime::Object*>(x[1]));
        }
        x[0] = 0;
        return core::Status::ok();
    }
    if (symbolName == "objc_sync_enter") {
        x[0] = x[0] == 0
            ? 0
            : static_cast<uint64_t>(runtime::objc_sync_enter(
                  reinterpret_cast<runtime::Object>(x[0])));
        return core::Status::ok();
    }
    if (symbolName == "objc_sync_exit") {
        x[0] = x[0] == 0
            ? 0
            : static_cast<uint64_t>(runtime::objc_sync_exit(
                  reinterpret_cast<runtime::Object>(x[0])));
        return core::Status::ok();
    }
    if (symbolName == "object_dispose") {
        x[0] = x[0] == 0
            ? 0
            : reinterpret_cast<uint64_t>(runtime::object_dispose(
                  reinterpret_cast<runtime::Object>(x[0])));
        return core::Status::ok();
    }
    if (symbolName == "object_setClass") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? reinterpret_cast<uint64_t>(runtime::object_setClass(
                  reinterpret_cast<runtime::Object>(x[0]),
                  reinterpret_cast<runtime::Class>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "protocol_conformsToProtocol") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? static_cast<uint64_t>(runtime::protocol_conformsToProtocol(
                  reinterpret_cast<runtime::Protocol*>(x[0]),
                  reinterpret_cast<runtime::Protocol*>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "sel_isEqual") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? static_cast<uint64_t>(runtime::sel_isEqual(
                  reinterpret_cast<runtime::Selector>(x[0]),
                  reinterpret_cast<runtime::Selector>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "objc_retainBlock") {
        x[0] = x[0] == 0
            ? 0
            : reinterpret_cast<uint64_t>(runtime::objc_retainBlock(
                  reinterpret_cast<runtime::Object>(x[0])));
        return core::Status::ok();
    }

    // Swift-facing SPI. Swift allocates ObjC class metadata inside guest
    // images and relies on Mosaic's translated resolver for realization, so
    // the in-place contract (objc_readClassPair returns its argument) is the
    // observable behaviour that matters here.
    if (symbolName == "objc_readClassPair") {
        return core::Status::ok();
    }
    if (symbolName == "_objc_realizeClassFromSwift") {
        // Case #1/#2: realization in place or new class. Mosaic never
        // relocates guest class metadata, so the class keeps its address.
        auto status = realizeGuestSwiftClass(frame, x[0]);
        if (!status) return status;
        return core::Status::ok();
    }
    if (symbolName == "_objc_rootAutorelease") {
        uint64_t result = 0;
        if (x[0] != 0 && autoreleaseWindowsHostObject(x[0], result)) {
            x[0] = result;
        }
        return core::Status::ok();
    }
    if (symbolName == "objc_constructInstance") {
        if (x[0] == 0 || x[1] == 0) {
            x[0] = 0;
            return core::Status::ok();
        }
        auto* bytes = writableRuntimeGuestBytes(frame, x[1], sizeof(uint64_t));
        if (bytes == nullptr) {
            return core::Status::error(
                core::StatusCode::InvalidFormat,
                "objc_constructInstance bytes are outside writable guest memory");
        }
        std::memcpy(bytes, &x[0], sizeof(uint64_t));
        x[0] = x[1];
        return core::Status::ok();
    }
    if (symbolName == "objc_destructInstance") {
        if (x[0] != 0) {
            uint64_t hostClass = 0;
            if (windowsHostObjectClass(x[0], hostClass)) {
                const auto object = reinterpret_cast<runtime::Object>(x[0]);
                runtime::call_cxx_destruct(object);
                runtime::objc_removeAssociatedObjects(object);
                runtime::objc_delete_weak_refs(object);
            }
        }
        return core::Status::ok();
    }
    if (symbolName == "objc_setHook_getClass") {
        return installGuestRuntimeHook(frame, gGetClassHook);
    }
    if (symbolName == "objc_setHook_getImageName") {
        return installGuestRuntimeHook(frame, gGetImageNameHook);
    }
    if (symbolName == "objc_setHook_lazyClassNamer") {
        return installGuestRuntimeHook(frame, gLazyClassNamerHook);
    }
    if (symbolName == "objc_addLoadImageFunc") {
        if (x[0] != 0) addWindowsLoadImageFunction(x[0]);
        x[0] = 0;
        return core::Status::ok();
    }

    return core::Status::error(core::StatusCode::Unsupported,
                               "unhandled libobjc2 runtime symbol: " +
                                   std::string(symbolName));
}

namespace {

runtime::Class runtimeClassFromToken(BridgeState& state, uint64_t token) {
    const auto host = reinterpret_cast<runtime::Class>(token);
    if (state.hostClasses.contains(host)) return host;
    if (const auto shadow = state.shadowByGuest.find(token);
        shadow != state.shadowByGuest.end()) {
        return shadow->second;
    }
    if (state.guestByShadow.contains(host)) return host;
    return nullptr;
}

uint64_t tokenFromRuntimeClass(BridgeState& state, runtime::Class cls) {
    if (cls == nullptr) return 0;
    const auto guest = state.guestByShadow.find(cls);
    return guest == state.guestByShadow.end()
        ? reinterpret_cast<uint64_t>(cls) : guest->second;
}

}  // namespace

bool windowsObjectRespondsToSelector(uint64_t object, uint64_t selector) {
    if (object == 0 || selector == 0) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    runtime::Class cls = nullptr;
    {
        std::lock_guard lock(state.mutex);
        if (const auto resolved = runtimeClassFromToken(state, object);
            resolved != nullptr) {
            cls = runtime::object_getClass(runtime::objectFromClass(resolved));
        } else if (state.hostObjects.contains(
                       reinterpret_cast<runtime::Object>(object))) {
            cls = runtime::object_getClass(
                reinterpret_cast<runtime::Object>(object));
        }
    }
    if (cls == nullptr) return false;
    const auto sel = reinterpret_cast<runtime::Selector>(selector);
    return runtime::class_respondsToSelector(cls, sel) != 0 ||
           runtime::class_getInstanceMethod(cls, sel) != nullptr;
}

bool windowsClassInstancesRespondToSelector(uint64_t clsToken, uint64_t selector) {
    if (clsToken == 0 || selector == 0) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    runtime::Class cls = nullptr;
    {
        std::lock_guard lock(state.mutex);
        cls = runtimeClassFromToken(state, clsToken);
    }
    if (cls == nullptr) return false;
    return runtime::class_getInstanceMethod(
               cls, reinterpret_cast<runtime::Selector>(selector)) != nullptr;
}

uint64_t windowsClassGetInstanceVariable(uint64_t clsToken,
                                         std::string_view name) {
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    runtime::Class cls = nullptr;
    {
        std::lock_guard lock(state.mutex);
        cls = runtimeClassFromToken(state, clsToken);
    }
    if (cls == nullptr) return 0;
    const std::string terminated(name);
    return reinterpret_cast<uint64_t>(
        runtime::class_getInstanceVariable(cls, terminated.c_str()));
}

std::string windowsIvarGetName(uint64_t ivar) {
    runtime::ensureRuntimeInitialized();
    const char* text = runtime::ivar_getName(reinterpret_cast<runtime::Ivar>(ivar));
    return text == nullptr ? std::string() : std::string(text);
}

std::string windowsIvarGetTypeEncoding(uint64_t ivar) {
    runtime::ensureRuntimeInitialized();
    const char* text = runtime::ivar_getTypeEncoding(
        reinterpret_cast<runtime::Ivar>(ivar));
    return text == nullptr ? std::string() : std::string(text);
}

std::vector<uint64_t> windowsClassCopyMethodList(uint64_t clsToken) {
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    runtime::Class cls = nullptr;
    {
        std::lock_guard lock(state.mutex);
        cls = runtimeClassFromToken(state, clsToken);
    }
    std::vector<uint64_t> methods;
    if (cls == nullptr) return methods;
    unsigned int count = 0;
    runtime::Method* list = runtime::class_copyMethodList(cls, &count);
    if (list == nullptr) return methods;
    for (unsigned int index = 0; index < count; ++index) {
        methods.push_back(reinterpret_cast<uint64_t>(list[index]));
    }
    return methods;
}

uint64_t windowsMethodGetName(uint64_t method) {
    runtime::ensureRuntimeInitialized();
    return reinterpret_cast<uint64_t>(
        runtime::method_getName(reinterpret_cast<runtime::Method>(method)));
}

std::string windowsMethodGetTypeEncoding(uint64_t method) {
    runtime::ensureRuntimeInitialized();
    const char* text = runtime::method_getTypeEncoding(
        reinterpret_cast<runtime::Method>(method));
    return text == nullptr ? std::string() : std::string(text);
}

uint32_t windowsMethodGetNumberOfArguments(uint64_t method) {
    runtime::ensureRuntimeInitialized();
    return static_cast<uint32_t>(runtime::method_getNumberOfArguments(
        reinterpret_cast<runtime::Method>(method)));
}

std::string windowsMethodCopyArgumentType(uint64_t method, uint32_t index) {
    runtime::ensureRuntimeInitialized();
    char* text = runtime::method_copyArgumentType(
        reinterpret_cast<runtime::Method>(method), index);
    if (text == nullptr) return {};
    std::string result(text);
    return result;
}

uint64_t windowsMethodSetImplementation(uint64_t method, uint64_t imp) {
    if (method == 0) return 0;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    const auto runtimeMethod = reinterpret_cast<runtime::Method>(method);
    if (const auto payload = state.guestMethods.find(runtimeMethod);
        payload != state.guestMethods.end()) {
        const uint64_t old = payload->second.implementation;
        payload->second.implementation = imp;
        return old;
    }
    const auto old = runtime::method_setImplementation(
        runtimeMethod, &guestMethodSentinel);
    state.guestMethods.insert_or_assign(
        runtimeMethod, GuestMethodPayload{imp, 0, {}, false});
    return reinterpret_cast<uint64_t>(old);
}

uint64_t windowsClassReplaceMethod(uint64_t clsToken, uint64_t selector,
                                   uint64_t imp, std::string_view types) {
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    runtime::Class cls = nullptr;
    {
        std::lock_guard lock(state.mutex);
        cls = runtimeClassFromToken(state, clsToken);
    }
    if (cls == nullptr || selector == 0) return 0;
    const auto sel = reinterpret_cast<runtime::Selector>(selector);
    const char* selectorText = runtime::sel_getName(sel);
    if (selectorText == nullptr) return 0;
    const std::string typeEncoding(types);
    const auto findOwnMethod = [&]() -> runtime::Method {
        unsigned int count = 0;
        runtime::Method* methods = runtime::class_copyMethodList(cls, &count);
        runtime::Method found = nullptr;
        for (unsigned int index = 0; index < count; ++index) {
            const auto method = methods[index];
            if (method == nullptr) continue;
            const char* name = runtime::sel_getName(runtime::method_getName(method));
            if (name != nullptr && std::strcmp(name, selectorText) == 0) {
                found = method;
                break;
            }
        }
        if (methods != nullptr) std::free(methods);
        return found;
    };
    runtime::Method method = findOwnMethod();
    uint64_t oldGuestImplementation = 0;
    if (method != nullptr) {
        std::lock_guard lock(state.mutex);
        if (const auto payload = state.guestMethods.find(method);
            payload != state.guestMethods.end()) {
            oldGuestImplementation = payload->second.implementation;
        } else {
            oldGuestImplementation = reinterpret_cast<uint64_t>(
                runtime::method_getImplementation(method));
        }
    }
    if (method == nullptr) {
        if (!runtime::class_addMethod(cls, sel, &guestMethodSentinel,
                                      typeEncoding.c_str())) {
            return 0;
        }
        method = findOwnMethod();
    } else {
        runtime::method_setImplementation(method, &guestMethodSentinel);
    }
    if (method == nullptr) return 0;
    {
        std::lock_guard lock(state.mutex);
        state.guestMethods.insert_or_assign(
            method, GuestMethodPayload{imp, clsToken, typeEncoding, false});
    }
    return oldGuestImplementation;
}

std::vector<uint64_t> windowsClassCopyPropertyList(uint64_t clsToken) {
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    runtime::Class cls = nullptr;
    {
        std::lock_guard lock(state.mutex);
        cls = runtimeClassFromToken(state, clsToken);
    }
    std::vector<uint64_t> properties;
    if (cls == nullptr) return properties;
    unsigned int count = 0;
    void** list = runtime::class_copyPropertyList(cls, &count);
    if (list == nullptr) return properties;
    for (unsigned int index = 0; index < count; ++index) {
        properties.push_back(reinterpret_cast<uint64_t>(list[index]));
    }
    return properties;
}

std::string windowsPropertyGetName(uint64_t property) {
    runtime::ensureRuntimeInitialized();
    const char* text = runtime::property_getName(
        reinterpret_cast<void*>(property));
    return text == nullptr ? std::string() : std::string(text);
}

std::string windowsPropertyCopyAttributeValue(uint64_t property,
                                              std::string_view attribute) {
    runtime::ensureRuntimeInitialized();
    const std::string name(attribute);
    char* text = runtime::property_copyAttributeValue(
        reinterpret_cast<void*>(property), name.c_str());
    if (text == nullptr) return {};
    return std::string(text);
}

std::vector<uint64_t> windowsClassCopyProtocolList(uint64_t clsToken) {
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    runtime::Class cls = nullptr;
    {
        std::lock_guard lock(state.mutex);
        cls = runtimeClassFromToken(state, clsToken);
    }
    std::vector<uint64_t> protocols;
    if (cls == nullptr) return protocols;
    unsigned int count = 0;
    runtime::Protocol** list = runtime::class_copyProtocolList(cls, &count);
    if (list == nullptr) return protocols;
    for (unsigned int index = 0; index < count; ++index) {
        protocols.push_back(reinterpret_cast<uint64_t>(list[index]));
    }
    return protocols;
}

uint64_t windowsObjcAllocateProtocol(std::string_view name) {
    runtime::ensureRuntimeInitialized();
    const std::string terminated(name);
    return reinterpret_cast<uint64_t>(
        runtime::objc_allocateProtocol(terminated.c_str()));
}

void windowsObjcRegisterProtocol(uint64_t protocol) {
    runtime::ensureRuntimeInitialized();
    if (protocol != 0) {
        runtime::objc_registerProtocol(
            reinterpret_cast<runtime::Protocol*>(protocol));
    }
}

bool windowsProtocolGetMethodDescription(
    uint64_t protocol, uint64_t selector, bool required, bool instance,
    uint64_t& outSelector, std::string& outTypes) {
    runtime::ensureRuntimeInitialized();
    if (protocol == 0) return false;
    const auto description = runtime::protocol_getMethodDescription(
        reinterpret_cast<runtime::Protocol*>(protocol),
        reinterpret_cast<runtime::Selector>(selector),
        required ? 1 : 0, instance ? 1 : 0);
    outSelector = reinterpret_cast<uint64_t>(description.name);
    outTypes = description.types == nullptr ? std::string()
                                            : std::string(description.types);
    return description.name != nullptr || description.types != nullptr;
}

std::vector<WindowsProtocolMethodDescription>
windowsProtocolCopyMethodDescriptionList(uint64_t protocol, bool required,
                                         bool instance) {
    runtime::ensureRuntimeInitialized();
    std::vector<WindowsProtocolMethodDescription> result;
    if (protocol == 0) return result;
    unsigned int count = 0;
    auto* list = runtime::protocol_copyMethodDescriptionList(
        reinterpret_cast<runtime::Protocol*>(protocol), required ? 1 : 0,
        instance ? 1 : 0, &count);
    if (list == nullptr) return result;
    for (unsigned int index = 0; index < count; ++index) {
        WindowsProtocolMethodDescription entry;
        entry.selector = reinterpret_cast<uint64_t>(list[index].name);
        entry.types = list[index].types == nullptr ? std::string()
                                                   : std::string(list[index].types);
        result.push_back(std::move(entry));
    }
    return result;
}

std::string windowsProtocolGetMethodTypeEncoding(
    uint64_t protocol, uint64_t selector, bool required, bool instance) {
    runtime::ensureRuntimeInitialized();
    if (protocol == 0) return {};
    const char* text = runtime::_protocol_getMethodTypeEncoding(
        reinterpret_cast<runtime::Protocol*>(protocol),
        reinterpret_cast<runtime::Selector>(selector),
        required ? 1 : 0, instance ? 1 : 0);
    return text == nullptr ? std::string() : std::string(text);
}

std::vector<uint64_t> windowsObjcCopyClassList() {
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    unsigned int count = 0;
    runtime::Class* list = runtime::objc_copyClassList(&count);
    std::vector<uint64_t> result;
    if (list == nullptr) return result;
    std::lock_guard lock(state.mutex);
    result.reserve(count);
    for (unsigned int index = 0; index < count; ++index) {
        result.push_back(tokenFromRuntimeClass(state, list[index]));
    }
    return result;
}

uint64_t windowsObjcGetMetaClass(std::string_view name) {
    runtime::ensureRuntimeInitialized();
    const std::string terminated(name);
    const auto meta = reinterpret_cast<runtime::Class>(
        runtime::objc_getMetaClass(terminated.c_str()));
    exposeHostClassObject(meta);
    return reinterpret_cast<uint64_t>(meta);
}

uint64_t windowsSelGetUid(std::string_view name) {
    runtime::ensureRuntimeInitialized();
    const std::string terminated(name);
    return reinterpret_cast<uint64_t>(
        runtime::sel_getUid(terminated.c_str()));
}

bool windowsObjectIsClass(uint64_t object) {
    if (object == 0) return false;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    return runtimeClassFromToken(state, object) != nullptr;
}

uint64_t windowsObjectGetIndexedIvars(uint64_t object) {
    runtime::ensureRuntimeInitialized();
    if (object == 0) return 0;
    return reinterpret_cast<uint64_t>(runtime::object_getIndexedIvars(
        reinterpret_cast<runtime::Object>(object)));
}

uint64_t windowsObjectGetIvar(uint64_t object, uint64_t ivar) {
    runtime::ensureRuntimeInitialized();
    if (object == 0 || ivar == 0) return 0;
    return reinterpret_cast<uint64_t>(runtime::object_getIvar(
        reinterpret_cast<runtime::Object>(object),
        reinterpret_cast<runtime::Ivar>(ivar)));
}

void windowsObjectSetIvar(uint64_t object, uint64_t ivar, uint64_t value) {
    runtime::ensureRuntimeInitialized();
    if (object == 0 || ivar == 0) return;
    runtime::object_setIvar(reinterpret_cast<runtime::Object>(object),
                            reinterpret_cast<runtime::Ivar>(ivar),
                            reinterpret_cast<runtime::Object>(value));
}

uint64_t windowsImpImplementationWithBlock(uint64_t block) {
    runtime::ensureRuntimeInitialized();
    if (block == 0) return 0;
    return reinterpret_cast<uint64_t>(runtime::imp_implementationWithBlock(
        reinterpret_cast<runtime::Object>(block)));
}

}  // namespace mosaic::objc

#endif
