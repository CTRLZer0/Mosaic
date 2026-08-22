#include <mosaic/foundation/FoundationOverlay.h>

#include <objc/message.h>
#include <objc/runtime.h>

#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <mosaic/core/Log.h>
#include <mosaic/objc/RuntimeBridge.h>

namespace mosaic::foundation {

namespace {

std::set<std::string>& overrideRegistry() {
    static std::set<std::string> registry;
    return registry;
}

std::mutex& mainBundleMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

id& guestMainBundle() {
    static id bundle = nil;
    return bundle;
}

id& guestProcessArguments() {
    static id arguments = nil;
    return arguments;
}

std::vector<id>& retainedFoundationObjects() {
    static auto* objects = new std::vector<id>;
    return *objects;
}

using ObjectMessage = id (*)(id, SEL);
using ObjectCStringMessage = id (*)(id, SEL, const char*);
using ObjectObjectMessage = id (*)(id, SEL, id);
using VoidObjectMessage = void (*)(id, SEL, id);

IMP& originalMainBundleImplementation() {
    static IMP implementation = nullptr;
    return implementation;
}

IMP& originalProcessArgumentsImplementation() {
    static IMP implementation = nullptr;
    return implementation;
}

id mosaicMainBundle(id self, SEL command) {
    {
        std::lock_guard lock(mainBundleMutex());
        if (guestMainBundle() != nil) {
            return guestMainBundle();
        }
    }
    const auto original = reinterpret_cast<ObjectMessage>(originalMainBundleImplementation());
    return original == nullptr ? nil : original(self, command);
}

id mosaicProcessArguments(id self, SEL command) {
    {
        std::lock_guard lock(mainBundleMutex());
        if (guestProcessArguments() != nil) {
            return guestProcessArguments();
        }
    }
    const auto original = reinterpret_cast<ObjectMessage>(originalProcessArgumentsImplementation());
    return original == nullptr ? nil : original(self, command);
}

} // namespace

void FoundationOverlay::apply() {
    core::logMessage(core::LogLevel::Info, "foundation",
                     "overlay applied on top of native Foundation");
}

bool FoundationOverlay::hasOverride(std::string_view className) {
    if (!objc::hasNativeClass(className)) {
        return false;
    }
    return overrideRegistry().count(std::string(className)) > 0;
}

core::Status FoundationOverlay::setGuestMainBundle(std::string_view bundlePath) {
    static std::once_flag swizzleOnce;
    static core::Status swizzleStatus;
    std::call_once(swizzleOnce, [] {
        Class bundleClass = objc_getClass("NSBundle");
        if (bundleClass == nullptr) {
            swizzleStatus = core::Status::error(core::StatusCode::NotFound,
                                                "native Foundation did not provide NSBundle");
            return;
        }
        Method method = class_getClassMethod(bundleClass, sel_registerName("mainBundle"));
        if (method == nullptr) {
            swizzleStatus = core::Status::error(core::StatusCode::NotFound,
                                                "NSBundle does not provide mainBundle");
            return;
        }
        originalMainBundleImplementation() =
            method_setImplementation(method, reinterpret_cast<IMP>(mosaicMainBundle));
        overrideRegistry().insert("NSBundle");
        swizzleStatus = core::Status::ok();
    });
    if (!swizzleStatus) {
        return swizzleStatus;
    }

    Class stringClass = objc_getClass("NSString");
    Class bundleClass = objc_getClass("NSBundle");
    if (stringClass == nullptr || bundleClass == nullptr) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "native Foundation bundle classes are unavailable");
    }
    const std::string terminatedPath(bundlePath);
    id path = reinterpret_cast<ObjectCStringMessage>(objc_msgSend)(
        reinterpret_cast<id>(stringClass), sel_registerName("stringWithUTF8String:"),
        terminatedPath.c_str());
    id bundle = reinterpret_cast<ObjectObjectMessage>(objc_msgSend)(
        reinterpret_cast<id>(bundleClass), sel_registerName("bundleWithPath:"), path);
    if (bundle == nil) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "Foundation could not open the guest application bundle");
    }
    reinterpret_cast<ObjectMessage>(objc_msgSend)(bundle, sel_registerName("retain"));
    {
        std::lock_guard lock(mainBundleMutex());
        retainedFoundationObjects().push_back(bundle);
        guestMainBundle() = bundle;
    }
    return core::Status::ok();
}

core::Status
FoundationOverlay::setGuestProcessArguments(const std::vector<std::string>& arguments) {
    static std::once_flag swizzleOnce;
    static core::Status swizzleStatus;
    std::call_once(swizzleOnce, [] {
        Class processInfoClass = objc_getClass("NSProcessInfo");
        if (processInfoClass == nullptr) {
            swizzleStatus = core::Status::error(core::StatusCode::NotFound,
                                                "native Foundation did not provide NSProcessInfo");
            return;
        }
        id processInfo = reinterpret_cast<ObjectMessage>(objc_msgSend)(
            reinterpret_cast<id>(processInfoClass), sel_registerName("processInfo"));
        Class concreteClass = object_getClass(processInfo);
        const SEL argumentsSelector = sel_registerName("arguments");
        Method method = class_getInstanceMethod(concreteClass, argumentsSelector);
        if (method == nullptr) {
            swizzleStatus = core::Status::error(core::StatusCode::NotFound,
                                                "NSProcessInfo does not provide arguments");
            return;
        }
        originalProcessArgumentsImplementation() = method_getImplementation(method);
        if (!class_addMethod(concreteClass, argumentsSelector,
                             reinterpret_cast<IMP>(mosaicProcessArguments),
                             method_getTypeEncoding(method))) {
            method_setImplementation(method, reinterpret_cast<IMP>(mosaicProcessArguments));
        }
        overrideRegistry().insert("NSProcessInfo");
        swizzleStatus = core::Status::ok();
    });
    if (!swizzleStatus) {
        return swizzleStatus;
    }

    Class stringClass = objc_getClass("NSString");
    Class arrayClass = objc_getClass("NSMutableArray");
    if (stringClass == nullptr || arrayClass == nullptr) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "native Foundation collection classes are unavailable");
    }
    id array = reinterpret_cast<ObjectMessage>(objc_msgSend)(reinterpret_cast<id>(arrayClass),
                                                             sel_registerName("array"));
    for (const auto& argument : arguments) {
        id string = reinterpret_cast<ObjectCStringMessage>(objc_msgSend)(
            reinterpret_cast<id>(stringClass), sel_registerName("stringWithUTF8String:"),
            argument.c_str());
        if (string == nil) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "guest argument is not valid UTF-8");
        }
        reinterpret_cast<VoidObjectMessage>(objc_msgSend)(array, sel_registerName("addObject:"),
                                                          string);
    }
    reinterpret_cast<ObjectMessage>(objc_msgSend)(array, sel_registerName("retain"));
    {
        std::lock_guard lock(mainBundleMutex());
        retainedFoundationObjects().push_back(array);
        guestProcessArguments() = array;
    }
    return core::Status::ok();
}

} // namespace mosaic::foundation
