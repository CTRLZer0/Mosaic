#include <mosaic/appkit/AppKitCompat.h>

#if defined(__APPLE__)
#include <objc/message.h>
#include <objc/runtime.h>
#endif

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "PlatformWindowPresenter.h"
#if defined(_WIN32)
#include "windows/Win32AppKitRuntime.h"
#endif

#if defined(_WIN32)
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/objc/RuntimeBridge.h>
#endif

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

detail::WindowRect platformRect(Rect rect) {
    return {rect.origin.x, rect.origin.y, rect.size.width, rect.size.height};
}

std::once_flag gInitialization;
core::Status gInitializationStatus;
std::map<std::string, uint64_t> gSymbols;

#if defined(__APPLE__)
id gApplication = nil;
std::vector<id> gRetainedUIObjects;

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

template <typename Value>
void setValueIvar(id object, const char* name, const Value& value) {
    Ivar ivar = class_getInstanceVariable(object_getClass(object), name);
    if (ivar == nullptr) {
        return;
    }
    auto* address = reinterpret_cast<std::byte*>(object) + ivar_getOffset(ivar);
    std::memcpy(address, &value, sizeof(Value));
}

template <typename Value>
Value getValueIvar(id object, const char* name) {
    Value value{};
    Ivar ivar = class_getInstanceVariable(object_getClass(object), name);
    if (ivar == nullptr) {
        return value;
    }
    const auto* address = reinterpret_cast<const std::byte*>(object) + ivar_getOffset(ivar);
    std::memcpy(&value, address, sizeof(Value));
    return value;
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

id viewInitialize(id self, SEL command, Rect frame) {
    (void)command;
    setValueIvar(self, "_frame", frame);
    void* platformView = detail::platformWindowPresenter().createView(platformRect(frame));
    setObjectIvar(self, "_platformView", reinterpret_cast<id>(platformView));
    return self;
}

void viewSetFrame(id self, SEL command, Rect frame) {
    (void)command;
    setValueIvar(self, "_frame", frame);
    detail::platformWindowPresenter().setViewFrame(
        reinterpret_cast<void*>(getObjectIvar(self, "_platformView")), platformRect(frame));
}

Rect viewFrame(id self, SEL command) {
    (void)command;
    return getValueIvar<Rect>(self, "_frame");
}

void viewAddSubview(id self, SEL command, id child) {
    (void)command;
    detail::platformWindowPresenter().addSubview(
        reinterpret_cast<void*>(getObjectIvar(self, "_platformView")),
        reinterpret_cast<void*>(getObjectIvar(child, "_platformView")));
    if (child != nil) {
        gRetainedUIObjects.push_back(child);
    }
}

id textFieldInitialize(id self, SEL command, Rect frame) {
    (void)command;
    setValueIvar(self, "_frame", frame);
    void* platformLabel = detail::platformWindowPresenter().createLabel(nullptr);
    detail::platformWindowPresenter().setViewFrame(platformLabel, platformRect(frame));
    setObjectIvar(self, "_platformView", reinterpret_cast<id>(platformLabel));
    return self;
}

void textFieldSetStringValue(id self, SEL command, id string) {
    (void)command;
    setObjectIvar(self, "_stringValue", string);
    detail::platformWindowPresenter().setLabelText(
        reinterpret_cast<void*>(getObjectIvar(self, "_platformView")),
        reinterpret_cast<void*>(string));
}

id textFieldStringValue(id self, SEL command) {
    (void)command;
    return getObjectIvar(self, "_stringValue");
}

void textFieldSetAlignment(id self, SEL command, uint64_t alignment) {
    (void)command;
    setValueIvar(self, "_alignment", alignment);
    detail::platformWindowPresenter().setLabelAlignment(
        reinterpret_cast<void*>(getObjectIvar(self, "_platformView")), alignment);
}

uint64_t textFieldAlignment(id self, SEL command) {
    (void)command;
    return getValueIvar<uint64_t>(self, "_alignment");
}

id textFieldLabelWithString(id self, SEL command, id string) {
    (void)command;
    Class textFieldClass = reinterpret_cast<Class>(self);
    id instance = class_createInstance(textFieldClass, 0);
    const Rect emptyFrame{};
    instance = textFieldInitialize(instance, sel_registerName("initWithFrame:"), emptyFrame);
    textFieldSetStringValue(instance, sel_registerName("setStringValue:"), string);
    return instance;
}

id buttonInitialize(id self, SEL command, Rect frame) {
    (void)command;
    setValueIvar(self, "_frame", frame);
    void* platformButton = detail::platformWindowPresenter().createButton(nullptr, self);
    detail::platformWindowPresenter().setViewFrame(platformButton, platformRect(frame));
    setObjectIvar(self, "_platformView", reinterpret_cast<id>(platformButton));
    return self;
}

void buttonPerformClick(id self, SEL command, id sender) {
    (void)command;
    (void)sender;
    id target = getObjectIvar(self, "_target");
    const SEL action = getValueIvar<SEL>(self, "_action");
    if (target != nil && action != nullptr &&
        class_respondsToSelector(object_getClass(target), action)) {
        reinterpret_cast<MessageVoidObject>(objc_msgSend)(target, action, self);
    }
}

id buttonWithTitle(id self, SEL command, id title, id target, SEL action) {
    (void)command;
    Class buttonClass = reinterpret_cast<Class>(self);
    id instance = class_createInstance(buttonClass, 0);
    setValueIvar(instance, "_frame", Rect{});
    setObjectIvar(instance, "_title", title);
    setObjectIvar(instance, "_target", target);
    setValueIvar(instance, "_action", action);
    setObjectIvar(instance, "_platformView",
                  reinterpret_cast<id>(detail::platformWindowPresenter().createButton(
                      reinterpret_cast<void*>(title), instance)));
    return instance;
}

id windowInitialize(id self, SEL command, Rect contentRect, uint64_t styleMask,
                    uint64_t backingStoreType, BOOL deferred) {
    (void)command;
    (void)styleMask;
    (void)backingStoreType;
    (void)deferred;
    id platformWindow = reinterpret_cast<id>(
        detail::platformWindowPresenter().createWindow(platformRect(contentRect)));
    setObjectIvar(self, "_platformWindow", platformWindow);
    Class viewClass = objc_getClass("NSView");
    if (viewClass != nullptr) {
        id contentView = class_createInstance(viewClass, 0);
        setValueIvar(contentView, "_frame", contentRect);
        setObjectIvar(contentView, "_platformView",
                      reinterpret_cast<id>(detail::platformWindowPresenter()
                                               .windowContentView(platformWindow)));
        setObjectIvar(self, "_contentView", contentView);
    }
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

id windowContentView(id self, SEL command) {
    (void)command;
    return getObjectIvar(self, "_contentView");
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

core::Status buildViewClass(Class objectClass, Class& out) {
    Class viewClass = objc_allocateClassPair(objectClass, "NSView", 0);
    if (viewClass == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not allocate compatibility NSView");
    }
    if (!class_addIvar(viewClass, "_frame", sizeof(Rect), 3,
                       "{CGRect={CGPoint=dd}{CGSize=dd}}") ||
        !class_addIvar(viewClass, "_platformView", sizeof(id), 3, "@") ||
        !addMethod(viewClass, "initWithFrame:", reinterpret_cast<IMP>(viewInitialize),
                   "@@:{CGRect={CGPoint=dd}{CGSize=dd}}") ||
        !addMethod(viewClass, "setFrame:", reinterpret_cast<IMP>(viewSetFrame),
                   "v@:{CGRect={CGPoint=dd}{CGSize=dd}}") ||
        !addMethod(viewClass, "frame", reinterpret_cast<IMP>(viewFrame),
                   "{CGRect={CGPoint=dd}{CGSize=dd}}@:") ||
        !addMethod(viewClass, "addSubview:", reinterpret_cast<IMP>(viewAddSubview),
                   "v@:@")) {
        objc_disposeClassPair(viewClass);
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not construct compatibility NSView");
    }
    objc_registerClassPair(viewClass);
    out = viewClass;
    return core::Status::ok();
}

core::Status buildTextFieldClass(Class viewClass, Class& out) {
    Class textFieldClass = objc_allocateClassPair(viewClass, "NSTextField", 0);
    if (textFieldClass == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not allocate compatibility NSTextField");
    }
    if (!class_addIvar(textFieldClass, "_stringValue", sizeof(id), 3, "@") ||
        !class_addIvar(textFieldClass, "_alignment", sizeof(uint64_t), 3, "Q") ||
        !addMethod(textFieldClass, "initWithFrame:",
                   reinterpret_cast<IMP>(textFieldInitialize),
                   "@@:{CGRect={CGPoint=dd}{CGSize=dd}}") ||
        !addMethod(textFieldClass, "setStringValue:",
                   reinterpret_cast<IMP>(textFieldSetStringValue), "v@:@") ||
        !addMethod(textFieldClass, "stringValue",
                   reinterpret_cast<IMP>(textFieldStringValue), "@@:") ||
        !addMethod(textFieldClass, "setAlignment:",
                   reinterpret_cast<IMP>(textFieldSetAlignment), "v@:Q") ||
        !addMethod(textFieldClass, "alignment",
                   reinterpret_cast<IMP>(textFieldAlignment), "Q@:")) {
        objc_disposeClassPair(textFieldClass);
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not construct compatibility NSTextField");
    }
    objc_registerClassPair(textFieldClass);
    Class metaClass = object_getClass(reinterpret_cast<id>(textFieldClass));
    if (!addMethod(metaClass, "labelWithString:",
                   reinterpret_cast<IMP>(textFieldLabelWithString), "@@:@")) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not install NSTextField.labelWithString");
    }
    out = textFieldClass;
    return core::Status::ok();
}

core::Status buildButtonClass(Class viewClass, Class& out) {
    Class buttonClass = objc_allocateClassPair(viewClass, "NSButton", 0);
    if (buttonClass == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not allocate compatibility NSButton");
    }
    if (!class_addIvar(buttonClass, "_title", sizeof(id), 3, "@") ||
        !class_addIvar(buttonClass, "_target", sizeof(id), 3, "@") ||
        !class_addIvar(buttonClass, "_action", sizeof(SEL), 3, ":") ||
        !addMethod(buttonClass, "initWithFrame:", reinterpret_cast<IMP>(buttonInitialize),
                   "@@:{CGRect={CGPoint=dd}{CGSize=dd}}") ||
        !addMethod(buttonClass, "performClick:", reinterpret_cast<IMP>(buttonPerformClick),
                   "v@:@")) {
        objc_disposeClassPair(buttonClass);
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not construct compatibility NSButton");
    }
    objc_registerClassPair(buttonClass);
    Class metaClass = object_getClass(reinterpret_cast<id>(buttonClass));
    if (!addMethod(metaClass, "buttonWithTitle:target:action:",
                   reinterpret_cast<IMP>(buttonWithTitle), "@@:@@:")) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not install NSButton factory");
    }
    out = buttonClass;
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
        !class_addIvar(windowClass, "_contentView", sizeof(id), 3, "@") ||
        !addMethod(windowClass, "initWithContentRect:styleMask:backing:defer:",
                   reinterpret_cast<IMP>(windowInitialize),
                   "@@:{CGRect={CGPoint=dd}{CGSize=dd}}QQB") ||
        !addMethod(windowClass, "setTitle:", reinterpret_cast<IMP>(windowSetTitle), "v@:@") ||
        !addMethod(windowClass, "title", reinterpret_cast<IMP>(windowTitle), "@@:") ||
        !addMethod(windowClass, "contentView", reinterpret_cast<IMP>(windowContentView),
                   "@@:") ||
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
    Class viewClass = nullptr;
    gInitializationStatus = buildViewClass(objectClass, viewClass);
    if (!gInitializationStatus) {
        return;
    }
    Class textFieldClass = nullptr;
    gInitializationStatus = buildTextFieldClass(viewClass, textFieldClass);
    if (!gInitializationStatus) {
        return;
    }
    Class buttonClass = nullptr;
    gInitializationStatus = buildButtonClass(viewClass, buttonClass);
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
    gSymbols.emplace("_OBJC_CLASS_$_NSView", reinterpret_cast<uint64_t>(viewClass));
    gSymbols.emplace("_OBJC_CLASS_$_NSTextField",
                     reinterpret_cast<uint64_t>(textFieldClass));
    gSymbols.emplace("_OBJC_CLASS_$_NSButton", reinterpret_cast<uint64_t>(buttonClass));
    gSymbols.emplace("_OBJC_CLASS_$_NSEvent", reinterpret_cast<uint64_t>(eventClass));
}

#elif defined(_WIN32)

void initializeCompatibilityRuntime() {
    gInitializationStatus = detail::initializeWin32AppKitRuntime(gSymbols);
}

#else

void initializeCompatibilityRuntime() {
    gInitializationStatus = core::Status::ok();
}

#endif

}  // namespace

AppKitCompat::AppKitCompat() {
    registerMapping("NSApplication", "UIApplication");
    registerMapping("NSWindow", "UIWindow");
    registerMapping("NSView", "UIView");
    registerMapping("NSButton", "UIButton");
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

core::Status AppKitCompat::runApplicationMain(
    int argc, uint64_t argv, int& exitCode) const {
#if defined(_WIN32)
    const auto status = initializeRuntime();
    if (!status) return status;
    return detail::runWin32ApplicationMain(argc, argv, exitCode);
#else
    (void)argc;
    (void)argv;
    exitCode = 0;
    return core::Status::error(core::StatusCode::Unsupported,
                               "translated NSApplicationMain is unavailable on this host");
#endif
}

void AppKitCompat::setGuestFunctionInvoker(GuestFunctionInvoker invoker) const {
#if defined(_WIN32)
    detail::setWin32AppKitGuestFunctionInvoker(std::move(invoker));
#else
    (void)invoker;
#endif
}

void AppKitCompat::setGuestFunctionVectorInvoker(
    GuestFunctionVectorInvoker invoker) const {
#if defined(_WIN32)
    detail::setWin32AppKitGuestFunctionVectorInvoker(std::move(invoker));
#else
    (void)invoker;
#endif
}

void AppKitCompat::setBundlePath(std::string path) const {
#if defined(_WIN32)
    detail::setWin32AppKitBundlePath(std::move(path));
#else
    (void)path;
#endif
}

uint64_t AppKitCompat::applicationDataSlot() const noexcept {
#if defined(_WIN32)
    return detail::win32AppKitApplicationSlot();
#else
    return 0;
#endif
}

std::optional<uint64_t> AppKitCompat::symbolAddressFor(std::string_view symbolName) const {
    const auto symbol = gSymbols.find(std::string(symbolName));
    if (symbol == gSymbols.end()) {
        return std::nullopt;
    }
    return symbol->second;
}

bool AppKitCompat::allocateCompatibilityObject(
    uint64_t classToken, uint64_t& objectToken) const {
#if defined(_WIN32)
    return detail::allocateWin32AppKitObject(classToken, objectToken);
#else
    (void)classToken;
    (void)objectToken;
    return false;
#endif
}

core::Status AppKitCompat::dispatchCompatibilityMessage(
    exec::AArch64GuestServiceCallFrame& frame, bool& handled) const {
#if defined(_WIN32)
    return detail::dispatchWin32AppKitMessage(frame, handled);
#else
    (void)frame;
    handled = false;
    return core::Status::ok();
#endif
}

core::Status AppKitCompat::dispatchCompatibilitySuperMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t superClassToken,
    bool& handled) const {
#if defined(_WIN32)
    return detail::dispatchWin32AppKitSuperMessage(frame, superClassToken,
                                                   handled);
#else
    (void)frame;
    (void)superClassToken;
    handled = false;
    return core::Status::ok();
#endif
}

PresentationBackend AppKitCompat::presentationBackend() const {
    switch (detail::platformWindowPresenter().backend()) {
        case detail::PlatformWindowBackend::UIKit: return PresentationBackend::UIKit;
        case detail::PlatformWindowBackend::Cocoa: return PresentationBackend::Cocoa;
        case detail::PlatformWindowBackend::Win32: return PresentationBackend::Win32;
        default: return PresentationBackend::Headless;
    }
}

size_t AppKitCompat::presentedWindowCount() const {
    return detail::platformWindowPresenter().presentedWindowCount();
}

size_t AppKitCompat::attachedViewCount() const {
    return detail::platformWindowPresenter().attachedViewCount();
}

void AppKitCompat::setHostScene(void* scene) const {
    detail::platformWindowPresenter().setHostScene(scene);
}

}  // namespace mosaic::appkit
