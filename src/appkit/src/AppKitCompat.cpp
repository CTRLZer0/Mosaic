#include <mosaic/appkit/AppKitCompat.h>

#include <objc/message.h>
#include <objc/runtime.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#include "PlatformWindowPresenter.h"

namespace mosaic::appkit {

namespace {

struct Point {
    double x;
    double y;
};

struct Size {
    double width;
    double height;
};

struct Rect {
    Point origin;
    Size size;
};

std::once_flag gInitialization;
core::Status gInitializationStatus;
std::map<std::string, uint64_t> gSymbols;
id gApplication = nil;

using MessageId = id (*)(id, SEL);
using MessageVoidObject = void (*)(id, SEL, id);

id getObjectIvar(id object, const char* name) {
    Ivar ivar = class_getInstanceVariable(object_getClass(object), name);
    return ivar == nullptr ? nil : object_getIvar(object, ivar);
}

void setObjectIvar(id object, const char* name, id value) {
    Ivar ivar = class_getInstanceVariable(object_getClass(object), name);
    if (ivar != nullptr) {
        object_setIvar(object, ivar, value);
    }
}

id applicationShared(id self, SEL command) {
    (void)command;
    if (gApplication == nil) {
        Class applicationClass = reinterpret_cast<Class>(self);
        id instance = class_createInstance(applicationClass, 0);
        gApplication =
            reinterpret_cast<MessageId>(objc_msgSend)(instance, sel_registerName("init"));
    }
    return gApplication;
}

void applicationSetDelegate(id self, SEL command, id delegate) {
    (void)command;
    setObjectIvar(self, "_delegate", delegate);
}

id applicationDelegate(id self, SEL command) {
    (void)command;
    return getObjectIvar(self, "_delegate");
}

void applicationActivate(id self, SEL command, BOOL ignoringOtherApplications) {
    (void)self;
    (void)command;
    (void)ignoringOtherApplications;
}

void applicationRun(id self, SEL command) {
    (void)command;
    id delegate = getObjectIvar(self, "_delegate");
    if (delegate == nil) {
        return;
    }
    const SEL didFinishLaunching = sel_registerName("applicationDidFinishLaunching:");
    Class delegateClass = object_getClass(delegate);
    if (delegateClass != nullptr &&
        class_respondsToSelector(delegateClass, didFinishLaunching)) {
        reinterpret_cast<MessageVoidObject>(objc_msgSend)(delegate, didFinishLaunching, nil);
    }
}

id windowInitialize(id self, SEL command, Rect contentRect, uint64_t styleMask,
                    uint64_t backingStoreType, BOOL deferred) {
    (void)command;
    (void)styleMask;
    (void)backingStoreType;
    (void)deferred;
    const detail::WindowRect rect{contentRect.origin.x, contentRect.origin.y,
                                  contentRect.size.width, contentRect.size.height};
    id platformWindow = reinterpret_cast<id>(detail::platformWindowPresenter().createWindow(rect));
    setObjectIvar(self, "_platformWindow", platformWindow);
    return self;
}

void windowSetTitle(id self, SEL command, id title) {
    (void)command;
    setObjectIvar(self, "_title", title);
    detail::platformWindowPresenter().setTitle(
        reinterpret_cast<void*>(getObjectIvar(self, "_platformWindow")),
        reinterpret_cast<void*>(title));
}

id windowTitle(id self, SEL command) {
    (void)command;
    return getObjectIvar(self, "_title");
}

void windowCenter(id self, SEL command) {
    (void)self;
    (void)command;
}

void windowMakeKeyAndOrderFront(id self, SEL command, id sender) {
    (void)command;
    (void)sender;
    detail::platformWindowPresenter().present(
        reinterpret_cast<void*>(getObjectIvar(self, "_platformWindow")));
}

bool addMethod(Class destination, const char* selectorName, IMP implementation,
               const char* types) {
    return class_addMethod(destination, sel_registerName(selectorName), implementation, types);
}

core::Status buildApplicationClass(Class objectClass, Class& out) {
    Class applicationClass = objc_allocateClassPair(objectClass, "NSApplication", 0);
    if (applicationClass == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not allocate compatibility NSApplication");
    }
    if (!class_addIvar(applicationClass, "_delegate", sizeof(id), 3, "@") ||
        !addMethod(applicationClass, "setDelegate:",
                   reinterpret_cast<IMP>(applicationSetDelegate), "v@:@") ||
        !addMethod(applicationClass, "delegate", reinterpret_cast<IMP>(applicationDelegate),
                   "@@:") ||
        !addMethod(applicationClass, "run", reinterpret_cast<IMP>(applicationRun), "v@:") ||
        !addMethod(applicationClass, "activateIgnoringOtherApps:",
                   reinterpret_cast<IMP>(applicationActivate), "v@:B")) {
        objc_disposeClassPair(applicationClass);
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not construct compatibility NSApplication");
    }
    objc_registerClassPair(applicationClass);
    Class metaClass = object_getClass(reinterpret_cast<id>(applicationClass));
    if (!addMethod(metaClass, "sharedApplication",
                   reinterpret_cast<IMP>(applicationShared), "@@:")) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not install NSApplication.sharedApplication");
    }
    out = applicationClass;
    return core::Status::ok();
}

core::Status buildWindowClass(Class objectClass, Class& out) {
    Class windowClass = objc_allocateClassPair(objectClass, "NSWindow", 0);
    if (windowClass == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not allocate compatibility NSWindow");
    }
    if (!class_addIvar(windowClass, "_title", sizeof(id), 3, "@") ||
        !class_addIvar(windowClass, "_platformWindow", sizeof(id), 3, "@") ||
        !addMethod(windowClass, "initWithContentRect:styleMask:backing:defer:",
                   reinterpret_cast<IMP>(windowInitialize),
                   "@@:{CGRect={CGPoint=dd}{CGSize=dd}}QQB") ||
        !addMethod(windowClass, "setTitle:", reinterpret_cast<IMP>(windowSetTitle), "v@:@") ||
        !addMethod(windowClass, "title", reinterpret_cast<IMP>(windowTitle), "@@:") ||
        !addMethod(windowClass, "center", reinterpret_cast<IMP>(windowCenter), "v@:") ||
        !addMethod(windowClass, "makeKeyAndOrderFront:",
                   reinterpret_cast<IMP>(windowMakeKeyAndOrderFront), "v@:@")) {
        objc_disposeClassPair(windowClass);
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not construct compatibility NSWindow");
    }
    objc_registerClassPair(windowClass);
    out = windowClass;
    return core::Status::ok();
}

core::Status buildEventClass(Class objectClass, Class& out) {
    Class eventClass = objc_allocateClassPair(objectClass, "NSEvent", 0);
    if (eventClass == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not allocate compatibility NSEvent");
    }
    objc_registerClassPair(eventClass);
    out = eventClass;
    return core::Status::ok();
}

void initializeCompatibilityRuntime() {
    Class objectClass = objc_getClass("NSObject");
    if (objectClass == nullptr) {
        gInitializationStatus =
            core::Status::error(core::StatusCode::NotFound,
                                "native Foundation did not provide NSObject");
        return;
    }
    if (objc_getClass("NSApplication") != nullptr || objc_getClass("NSWindow") != nullptr) {
        gInitializationStatus =
            core::Status::error(core::StatusCode::Unsupported,
                                "host AppKit classes conflict with the compatibility runtime");
        return;
    }
    Class applicationClass = nullptr;
    gInitializationStatus = buildApplicationClass(objectClass, applicationClass);
    if (!gInitializationStatus) {
        return;
    }
    Class windowClass = nullptr;
    gInitializationStatus = buildWindowClass(objectClass, windowClass);
    if (!gInitializationStatus) {
        return;
    }
    Class eventClass = nullptr;
    gInitializationStatus = buildEventClass(objectClass, eventClass);
    if (!gInitializationStatus) {
        return;
    }
    gSymbols.emplace("_NSApp", reinterpret_cast<uint64_t>(&gApplication));
    gSymbols.emplace("_OBJC_CLASS_$_NSApplication",
                     reinterpret_cast<uint64_t>(applicationClass));
    gSymbols.emplace("_OBJC_CLASS_$_NSWindow", reinterpret_cast<uint64_t>(windowClass));
    gSymbols.emplace("_OBJC_CLASS_$_NSEvent", reinterpret_cast<uint64_t>(eventClass));
}

}  // namespace

AppKitCompat::AppKitCompat() {
    registerMapping("NSApplication", "UIApplication");
    registerMapping("NSWindow", "UIWindow");
    registerMapping("NSView", "UIView");
}

void AppKitCompat::registerMapping(std::string_view macClass, std::string_view iOSClass) {
    ClassMapping mapping;
    mapping.macOSClass = std::string(macClass);
    mapping.iOSClass = std::string(iOSClass);
    mappings_[mapping.macOSClass] = std::move(mapping);
}

std::optional<ClassMapping> AppKitCompat::mappingFor(std::string_view macClass) const {
    auto it = mappings_.find(std::string(macClass));
    if (it == mappings_.end()) {
        return std::nullopt;
    }
    return it->second;
}

core::Status AppKitCompat::initializeRuntime() const {
    std::call_once(gInitialization, initializeCompatibilityRuntime);
    return gInitializationStatus;
}

std::optional<uint64_t> AppKitCompat::symbolAddressFor(std::string_view symbolName) const {
    const auto symbol = gSymbols.find(std::string(symbolName));
    if (symbol == gSymbols.end()) {
        return std::nullopt;
    }
    return symbol->second;
}

PresentationBackend AppKitCompat::presentationBackend() const {
    return detail::platformWindowPresenter().backend() ==
                   detail::PlatformWindowBackend::UIKit
               ? PresentationBackend::UIKit
               : PresentationBackend::Headless;
}

size_t AppKitCompat::presentedWindowCount() const {
    return detail::platformWindowPresenter().presentedWindowCount();
}

void AppKitCompat::setHostScene(void* scene) const {
    detail::platformWindowPresenter().setHostScene(scene);
}

}  // namespace mosaic::appkit
