// Mosaic — Windows guest Objective-C bridge backed by CTRLZer0 libobjc2.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#if defined(_WIN32) && defined(MOSAIC_USE_LIBOBJC2)

#include "LibObjC2ABI.h"
#include "RuntimeBridgeInternal.h"

#include <algorithm>
#include <array>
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
    std::unordered_map<uint64_t, uint64_t> pendingSuperclassByGuest;
    std::unordered_map<runtime::Method, GuestMethodPayload> guestMethods;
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
    const auto target = state.shadowByGuest.find(category.targetClass);
    if (target == state.shadowByGuest.end()) {
        installed = false;
        return core::Status::ok();
    }
    auto status = installMethods(state, target->second, category.targetClass,
                                 category.instanceMethods, false, true);
    if (!status) return status;
    status = installMethods(state, target->second, category.targetClass,
                            category.classMethods, true, true);
    if (!status) return status;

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
        if (super == state.shadowByGuest.end()) {
            superclassPending = true;
        } else {
            superclass = super->second;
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

    runtime::objc_registerClassPair(cls);
    state.shadowByGuest.emplace(descriptor.address, cls);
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
    return guest == state.guestByShadow.end()
        ? std::nullopt : std::optional<uint64_t>(guest->second);
}

std::optional<ObjectiveCMethodResolution> resolveMethod(
    uint64_t classValue, uint64_t selector, bool classMethod) {
    if (classValue == 0 || selector == 0) return std::nullopt;
    runtime::ensureRuntimeInitialized();
    if (!detail::isRegisteredSelector(reinterpret_cast<SEL>(selector))) return std::nullopt;

    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    const auto shadow = state.shadowByGuest.find(classValue);
    if (shadow == state.shadowByGuest.end()) return std::nullopt;

    const auto runtimeSelector = reinterpret_cast<runtime::Selector>(selector);
    const runtime::Method method = classMethod
        ? runtime::class_getClassMethod(shadow->second, runtimeSelector)
        : runtime::class_getInstanceMethod(shadow->second, runtimeSelector);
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
    return static_cast<void*>(runtime::classFromObject(
        runtime::objc_getClass(terminated.c_str())));
}

void* nativeMetaClass(std::string_view className) {
    const auto cls = static_cast<runtime::Class>(nativeClass(className));
    if (cls == nullptr) return nullptr;
    return static_cast<void*>(
        runtime::object_getClass(runtime::objectFromClass(cls)));
}

core::Status ensureWindowsHostClass(std::string_view className,
                                    std::string_view superclassName,
                                    void*& outClass) {
    runtime::ensureRuntimeInitialized();
    const std::string name(className);
    const std::string superName(superclassName);
    if (auto existing = runtime::objc_getClass(name.c_str()); existing != nullptr) {
        const auto cls = runtime::classFromObject(existing);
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
    runtime::objc_registerClassPair(cls);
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
    auto object = runtime::class_createInstance(
        static_cast<runtime::Class>(hostClass), 0);
    if (object != nullptr) {
        std::lock_guard lock(state.mutex);
        state.hostObjects.insert(object);
    }
    return static_cast<void*>(object);
}

void* createWindowsGuestObject(uint64_t guestClass) {
    if (guestClass == 0) return nullptr;
    runtime::ensureRuntimeInitialized();
    auto& state = bridgeState();
    std::lock_guard lock(state.mutex);
    const auto shadow = state.shadowByGuest.find(guestClass);
    if (shadow == state.shadowByGuest.end()) return nullptr;
    auto object = runtime::class_createInstance(shadow->second, 0);
    if (object != nullptr) state.hostObjects.insert(object);
    return static_cast<void*>(object);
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

bool getWindowsHostProperty(uint64_t object, uint64_t selector,
                            ptrdiff_t offset, bool atomic, uint64_t& result) {
    if (object == 0) { result = 0; return true; }
    if (offset < 0) return false;
    runtime::ensureRuntimeInitialized();
    if (!detail::isRegisteredSelector(reinterpret_cast<SEL>(selector))) return false;
    const auto value = reinterpret_cast<runtime::Object>(object);
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (!state.hostObjects.contains(value)) return false;
        const auto cls = runtime::object_getClass(value);
        const size_t instanceSize = runtime::class_getInstanceSize(cls);
        if (static_cast<size_t>(offset) > instanceSize ||
            sizeof(runtime::Object) > instanceSize - static_cast<size_t>(offset)) return false;
    }
    result = reinterpret_cast<uint64_t>(runtime::objc_getProperty(
        value, reinterpret_cast<runtime::Selector>(selector), offset, atomic));
    return true;
}

bool setWindowsHostPropertyAtomicCopy(uint64_t object, uint64_t selector,
                                      uint64_t propertyValue, ptrdiff_t offset) {
    if (object == 0 || offset < 0) return object == 0;
    runtime::ensureRuntimeInitialized();
    if (!detail::isRegisteredSelector(reinterpret_cast<SEL>(selector))) return false;
    const auto value = reinterpret_cast<runtime::Object>(object);
    const auto property = reinterpret_cast<runtime::Object>(propertyValue);
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (!state.hostObjects.contains(value)) return false;
        if (property != nullptr && !state.hostObjects.contains(property) &&
            !state.hostClasses.contains(reinterpret_cast<runtime::Class>(propertyValue))) return false;
        const auto cls = runtime::object_getClass(value);
        const size_t instanceSize = runtime::class_getInstanceSize(cls);
        if (static_cast<size_t>(offset) > instanceSize ||
            sizeof(runtime::Object) > instanceSize - static_cast<size_t>(offset)) return false;
    }
    runtime::objc_setProperty_atomic_copy(
        value, reinterpret_cast<runtime::Selector>(selector), property, offset);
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
        if (const auto found = state.autoreleasesByPool.find(pool);
            found != state.autoreleasesByPool.end()) {
            for (const auto& [object, releases] : found->second) {
                if (state.hostObjects.contains(object) &&
                    runtime::object_getRetainCount_np(object) <= releases) {
                    state.hostObjects.erase(object);
                }
            }
            state.autoreleasesByPool.erase(found);
        }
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
        result = reinterpret_cast<uint64_t>(runtime::object_getClass(
            reinterpret_cast<runtime::Object>(object)));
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
    runtime::objc_setProperty_nonatomic_copy(
        reinterpret_cast<runtime::Object>(object),
        reinterpret_cast<runtime::Selector>(selector),
        reinterpret_cast<runtime::Object>(value), offset);
    return true;
}

void* copyWindowsBlock(const void* block) {
    if (block == nullptr) return nullptr;
    runtime::ensureRuntimeInitialized();
    return runtime::_Block_copy(block);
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
    result = reinterpret_cast<uint64_t>(runtime::class_getSuperclass(value));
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
    }
    if (runtimeClass == nullptr) return false;
    const char* name = runtime::class_getName(runtimeClass);
    if (name == nullptr) return false;
    result = name;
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
        return superclass == nullptr ? uint64_t{0}
                                     : reinterpret_cast<uint64_t>(superclass);
    }
    const auto shadow = state.shadowByGuest.find(cls);
    if (shadow == state.shadowByGuest.end()) return std::nullopt;
    const auto superclass = runtime::class_getSuperclass(shadow->second);
    if (superclass == nullptr) return uint64_t{0};
    if (const auto guest = state.guestByShadow.find(superclass);
        guest != state.guestByShadow.end()) {
        return guest->second;
    }
    return reinterpret_cast<uint64_t>(superclass);
}

bool releaseWindowsHostObject(uint64_t object) {
    if (object == 0) return true;
    runtime::ensureRuntimeInitialized();
    const auto value = reinterpret_cast<runtime::Object>(object);
    {
        auto& state = bridgeState();
        std::lock_guard lock(state.mutex);
        if (state.hostClasses.contains(reinterpret_cast<runtime::Class>(object))) return true;
        if (!state.hostObjects.contains(value)) return false;
        if (runtime::object_getRetainCount_np(value) <= 1) state.hostObjects.erase(value);
    }
    runtime::objc_release(value);
    return true;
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
        const auto* cls = symbolName == "objc_getClass"
            ? reinterpret_cast<runtime::Class>(
                  runtime::objc_getClass(stringArgument.c_str()))
            : reinterpret_cast<runtime::Class>(
                  runtime::objc_lookUpClass(stringArgument.c_str()));
        x[0] = reinterpret_cast<uint64_t>(cls);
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
        x[0] = x[0] == 0
            ? 0
            : reinterpret_cast<uint64_t>(runtime::class_createInstance(
                  reinterpret_cast<runtime::Class>(x[0]),
                  static_cast<size_t>(x[1])));
        return core::Status::ok();
    }
    if (symbolName == "class_getClassMethod") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? reinterpret_cast<uint64_t>(runtime::class_getClassMethod(
                  reinterpret_cast<runtime::Class>(x[0]),
                  reinterpret_cast<runtime::Selector>(x[1])))
            : 0;
        return core::Status::ok();
    }
    if (symbolName == "class_getInstanceSize") {
        x[0] = x[0] == 0
            ? 0
            : static_cast<uint64_t>(runtime::class_getInstanceSize(
                  reinterpret_cast<runtime::Class>(x[0])));
        return core::Status::ok();
    }
    if (symbolName == "class_getMethodImplementation") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? reinterpret_cast<uint64_t>(runtime::method_getImplementation(
                  runtime::class_getInstanceMethod(
                      reinterpret_cast<runtime::Class>(x[0]),
                      reinterpret_cast<runtime::Selector>(x[1]))))
            : 0;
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
        x[0] = x[0] == 0
            ? 0
            : reinterpret_cast<uint64_t>(runtime::method_getImplementation(
                  reinterpret_cast<runtime::Method>(x[0])));
        return core::Status::ok();
    }
    if (symbolName == "class_getInstanceMethod") {
        x[0] = (x[0] != 0 && x[1] != 0)
            ? reinterpret_cast<uint64_t>(runtime::class_getInstanceMethod(
                  reinterpret_cast<runtime::Class>(x[0]),
                  reinterpret_cast<runtime::Selector>(x[1])))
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
        std::lock_guard lock(gObjectiveCRuntimeHookMutex);
        if (x[0] != 0) gLoadImageFunctions.push_back(x[0]);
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
    const auto shadow = state.shadowByGuest.find(token);
    return shadow == state.shadowByGuest.end() ? nullptr : shadow->second;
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
    runtime::ensureRuntimeInitialized();
    return reinterpret_cast<uint64_t>(runtime::method_setImplementation(
        reinterpret_cast<runtime::Method>(method),
        reinterpret_cast<runtime::Imp>(imp)));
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
    if (cls == nullptr) return 0;
    const std::string typeEncoding(types);
    return reinterpret_cast<uint64_t>(runtime::class_replaceMethod(
        cls, reinterpret_cast<runtime::Selector>(selector),
        reinterpret_cast<runtime::Imp>(imp), typeEncoding.c_str()));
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
    return reinterpret_cast<uint64_t>(
        runtime::objc_getMetaClass(terminated.c_str()));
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
