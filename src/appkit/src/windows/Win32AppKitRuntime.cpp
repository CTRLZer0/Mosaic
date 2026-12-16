// Mosaic — Win32 host objects for the AppKit compatibility surface.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32AppKitRuntime.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "../PlatformWindowPresenter.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <mosaic/appkit/SemanticWindow.h>
#include <mosaic/core/PropertyList.h>
#include <mosaic/appkit/SemanticView.h>
#include <mosaic/appkit/SemanticOpenGL.h>
#include <mosaic/graphics/AngleProvider.h>
#include <mosaic/graphics/GraphicsBackendC.h>
#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

namespace mosaic::appkit::detail {
namespace {

enum class HostClassKind : uint8_t {
    Application,
    Window,
    View,
    TextField,
    Button,
    Event,
    Alert,
    Workspace,
    Screen,
    OpenGLPixelFormat,
    OpenGLContext,
    Generic,
};
struct HostObject {
    HostClassKind kind;
    void* platformWindow = nullptr;
    void* platformView = nullptr;
    uint64_t contentViewObject = 0;
    uint64_t messageTextObject = 0;
    uint64_t informativeTextObject = 0;
    uint64_t stringObject = 0;
    size_t stringLength = 0;
    MosaicAppKitWindowSemanticState windowSemantic{};
    MosaicAppKitViewSemanticState viewSemantic{};
    MosaicAppKitOpenGLPixelFormatSemanticState pixelFormatSemantic{};
    MosaicAppKitOpenGLContextSemanticState openGLContextSemantic{};
    MOSAICAngleContext* angleContext = nullptr;
};

struct Win32AppKitState {
    void* objectClass = nullptr;
    void* applicationClass = nullptr;
    void* windowClass = nullptr;
    void* viewClass = nullptr;
    void* textFieldClass = nullptr;
    void* buttonClass = nullptr;
    void* eventClass = nullptr;
    void* alertClass = nullptr;
    void* workspaceClass = nullptr;
    void* screenClass = nullptr;
    void* openGLPixelFormatClass = nullptr;
    void* openGLContextClass = nullptr;
    void* viewControllerClass = nullptr;
    void* windowControllerClass = nullptr;
    void* savePanelClass = nullptr;
    void* runningApplicationClass = nullptr;
    uint64_t runningApplicationObject = 0;
    std::unordered_map<std::string, void*> genericClasses;
    std::unordered_map<uint64_t, uint64_t> sharedDocumentControllers;
    uint64_t applicationObject = 0;
    uint64_t workspaceObject = 0;
    uint64_t screenObject = 0;
    int64_t nextWindowNumber = 1;
    std::mutex mutex;
    std::unordered_map<uint64_t, std::unique_ptr<HostObject>> objects;
};

Win32AppKitState& state() {
    static auto* value = new Win32AppKitState;
    return *value;
}

thread_local uint64_t currentOpenGLContext = 0;

std::optional<HostClassKind> classKindForToken(uint64_t token) {
    auto& value = state();
    const auto matches = [token](void* baseClass) {
        return token == reinterpret_cast<uint64_t>(baseClass) ||
            objc::isWindowsHostSubclassOf(reinterpret_cast<void*>(token), baseClass);
    };
    if (matches(value.applicationClass)) {
        return HostClassKind::Application;
    }
    if (matches(value.windowClass)) {
        return HostClassKind::Window;
    }
    if (matches(value.textFieldClass)) {
        return HostClassKind::TextField;
    }
    if (matches(value.buttonClass)) {
        return HostClassKind::Button;
    }
    if (matches(value.viewClass)) {
        return HostClassKind::View;
    }
    if (matches(value.eventClass)) {
        return HostClassKind::Event;
    }
    if (matches(value.alertClass)) {
        return HostClassKind::Alert;
    }
    if (matches(value.workspaceClass)) {
        return HostClassKind::Workspace;
    }
    if (matches(value.screenClass)) {
        return HostClassKind::Screen;
    }
    if (matches(value.openGLPixelFormatClass)) {
        return HostClassKind::OpenGLPixelFormat;
    }
    if (matches(value.openGLContextClass)) {
        return HostClassKind::OpenGLContext;
    }
    if (matches(value.viewControllerClass) || matches(value.windowControllerClass) ||
        matches(value.savePanelClass) || matches(value.runningApplicationClass)) {
        return HostClassKind::Generic;
    }
    for (const auto& [name, genericClass] : value.genericClasses) {
        (void)name;
        if (matches(genericClass)) return HostClassKind::Generic;
    }
    if (objc::isWindowsHostClass(reinterpret_cast<void*>(token))) {
        return HostClassKind::Generic;
    }
    return std::nullopt;
}

HostObject* objectForToken(uint64_t token) {
    auto& value = state();
    std::lock_guard lock(value.mutex);
    const auto found = value.objects.find(token);
    return found == value.objects.end() ? nullptr : found->second.get();
}
double vectorDouble(const exec::AArch64GuestServiceCallFrame& frame,
                    size_t index) {
    double value = 0;
    const uint64_t bits = frame.vectors[index][0];
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

void setVectorDouble(exec::AArch64GuestServiceCallFrame& frame,
                     size_t index, double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    frame.vectors[index][0] = bits;
}

MosaicAppKitSemanticRect vectorRect(
    const exec::AArch64GuestServiceCallFrame& frame) {
    return {vectorDouble(frame, 0), vectorDouble(frame, 1),
            vectorDouble(frame, 2), vectorDouble(frame, 3)};
}

MosaicAppKitSemanticSize vectorSize(
    const exec::AArch64GuestServiceCallFrame& frame) {
    return {vectorDouble(frame, 0), vectorDouble(frame, 1)};
}

void setVectorRect(exec::AArch64GuestServiceCallFrame& frame,
                   MosaicAppKitSemanticRect value) {
    setVectorDouble(frame, 0, value.x);
    setVectorDouble(frame, 1, value.y);
    setVectorDouble(frame, 2, value.width);
    setVectorDouble(frame, 3, value.height);
}

void setVectorSize(exec::AArch64GuestServiceCallFrame& frame,
                   MosaicAppKitSemanticSize value) {
    setVectorDouble(frame, 0, value.width);
    setVectorDouble(frame, 1, value.height);
}

WindowRect platformRect(MosaicAppKitSemanticRect value) {
    return {value.x, value.y, value.width, value.height};
}

bool readGuestBytes(const exec::AArch64GuestServiceCallFrame& frame,
                    uint64_t address, void* out, size_t size) {
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Read) ||
            address < region.guestBase) continue;
        const uint64_t offset = address - region.guestBase;
        if (offset > region.size || size > region.size - static_cast<size_t>(offset)) continue;
        std::memcpy(out, region.hostBase + static_cast<size_t>(offset), size);
        return true;
    }
    return false;
}

bool writeGuestBytes(exec::AArch64GuestServiceCallFrame& frame,
                     uint64_t address, const void* source, size_t size) {
    for (const auto& region : frame.memory) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, exec::GuestMemoryAccess::Write) ||
            address < region.guestBase) continue;
        const uint64_t offset = address - region.guestBase;
        if (offset > region.size || size > region.size - static_cast<size_t>(offset)) continue;
        std::memcpy(region.hostBase + static_cast<size_t>(offset), source, size);
        return true;
    }
    return false;
}

std::optional<std::string> guestConstantString(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t object) {
    if (object == 0) return std::string{};
    uint64_t bytesAddress = 0;
    uint64_t length = 0;
    if (!readGuestBytes(frame, object + 16, &bytesAddress, sizeof(bytesAddress)) ||
        !readGuestBytes(frame, object + 24, &length, sizeof(length)) ||
        length > (1U << 20)) return std::nullopt;
    std::string text(static_cast<size_t>(length), '\0');
    if (length != 0 && !readGuestBytes(frame, bytesAddress, text.data(), text.size()))
        return std::nullopt;
    return text;
}

core::Status ensureClass(std::string_view name, std::string_view superclass,
                         void*& outClass) {
    return objc::ensureWindowsHostClass(name, superclass, outClass);
}

core::Status registerObject(uint64_t objectToken, HostClassKind kind) {
    if (objectToken == 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 could not create AppKit host object");
    }
    auto object = std::make_unique<HostObject>();
    object->kind = kind;
    auto& value = state();
    std::lock_guard lock(value.mutex);
    if (kind == HostClassKind::Window) {
        MosaicAppKitWindowSemanticInit(&object->windowSemantic);
        MosaicAppKitWindowSemanticSetWindowNumber(
            &object->windowSemantic, value.nextWindowNumber++);
    }
    if (kind == HostClassKind::View || kind == HostClassKind::TextField ||
        kind == HostClassKind::Button) {
        MosaicAppKitViewSemanticInit(&object->viewSemantic);
    }
    if (kind == HostClassKind::OpenGLPixelFormat)
        MosaicAppKitOpenGLPixelFormatInit(&object->pixelFormatSemantic);
    if (kind == HostClassKind::OpenGLContext)
        MosaicAppKitOpenGLContextInit(&object->openGLContextSemantic, 0, 0);
    value.objects.emplace(objectToken, std::move(object));
    return core::Status::ok();
}

}  // namespace
core::Status initializeWin32AppKitRuntime(
    std::map<std::string, uint64_t>& symbols) {
    auto& value = state();
    auto status = ensureClass("NSObject", {}, value.objectClass);
    if (!status) return status;
    status = ensureClass("NSApplication", "NSObject", value.applicationClass);
    if (!status) return status;
    status = ensureClass("NSWindow", "NSObject", value.windowClass);
    if (!status) return status;
    status = ensureClass("NSView", "NSObject", value.viewClass);
    if (!status) return status;
    status = objc::addWindowsHostMethodStub(
        value.viewClass, true, objc::internSelector("clipsToBounds"), "c@:", false);
    if (!status) return status;
    status = ensureClass("NSTextField", "NSView", value.textFieldClass);
    if (!status) return status;
    status = ensureClass("NSButton", "NSView", value.buttonClass);
    if (!status) return status;
    status = ensureClass("NSEvent", "NSObject", value.eventClass);
    if (!status) return status;
    status = ensureClass("NSAlert", "NSObject", value.alertClass);
    if (!status) return status;
    status = ensureClass("NSWorkspace", "NSObject", value.workspaceClass);
    if (!status) return status;
    status = ensureClass("NSScreen", "NSObject", value.screenClass);
    if (!status) return status;
    status = ensureClass("NSOpenGLPixelFormat", "NSObject", value.openGLPixelFormatClass);
    if (!status) return status;
    status = ensureClass("NSOpenGLContext", "NSObject", value.openGLContextClass);
    if (!status) return status;
    status = ensureClass("NSViewController", "NSObject", value.viewControllerClass);
    if (!status) return status;
    status = ensureClass("NSWindowController", "NSObject", value.windowControllerClass);
    if (!status) return status;
    status = ensureClass("NSSavePanel", "NSWindow", value.savePanelClass);
    if (!status) return status;
    status = ensureClass("NSRunningApplication", "NSObject",
                         value.runningApplicationClass);
    if (!status) return status;
    for (const char* className : {"NSBitmapImageRep", "NSColor", "NSColorSpace",
                                  "NSFont", "NSFontManager", "NSGraphicsContext", "NSImage",
                                  "NSImageSymbolConfiguration", "NSMutableAttributedString",
                                  "NSPageLayout", "NSPrintInfo", "NSPrintPanel"}) {
        void* genericClass = nullptr;
        status = ensureClass(className, "NSObject", genericClass);
        if (!status) return status;
        value.genericClasses.emplace(className, genericClass);
    }

    void* application = objc::createWindowsHostObject(value.applicationClass);
    value.applicationObject = reinterpret_cast<uint64_t>(application);
    status = registerObject(value.applicationObject, HostClassKind::Application);
    if (!status) return status;
    void* workspace = objc::createWindowsHostObject(value.workspaceClass);
    value.workspaceObject = reinterpret_cast<uint64_t>(workspace);
    status = registerObject(value.workspaceObject, HostClassKind::Workspace);
    if (!status) return status;
    void* screen = objc::createWindowsHostObject(value.screenClass);
    value.screenObject = reinterpret_cast<uint64_t>(screen);
    status = registerObject(value.screenObject, HostClassKind::Screen);
    if (!status) return status;
    void* runningApplication =
        objc::createWindowsHostObject(value.runningApplicationClass);
    value.runningApplicationObject = reinterpret_cast<uint64_t>(runningApplication);
    status = registerObject(value.runningApplicationObject, HostClassKind::Generic);
    if (!status) return status;
    symbols.emplace("_OBJC_CLASS_$_NSApplication",
                    reinterpret_cast<uint64_t>(value.applicationClass));
    symbols.emplace("_OBJC_CLASS_$_NSWindow",
                    reinterpret_cast<uint64_t>(value.windowClass));
    symbols.emplace("_OBJC_CLASS_$_NSView",
                    reinterpret_cast<uint64_t>(value.viewClass));
    symbols.emplace("_OBJC_CLASS_$_NSTextField",
                    reinterpret_cast<uint64_t>(value.textFieldClass));
    symbols.emplace("_OBJC_CLASS_$_NSButton",
                    reinterpret_cast<uint64_t>(value.buttonClass));
    symbols.emplace("_OBJC_CLASS_$_NSEvent",
                    reinterpret_cast<uint64_t>(value.eventClass));
    symbols.emplace("_OBJC_CLASS_$_NSAlert",
                    reinterpret_cast<uint64_t>(value.alertClass));
    symbols.emplace("_OBJC_CLASS_$_NSWorkspace",
                    reinterpret_cast<uint64_t>(value.workspaceClass));
    symbols.emplace("_OBJC_CLASS_$_NSScreen",
                    reinterpret_cast<uint64_t>(value.screenClass));
    symbols.emplace("_OBJC_CLASS_$_NSOpenGLPixelFormat",
                    reinterpret_cast<uint64_t>(value.openGLPixelFormatClass));
    symbols.emplace("_OBJC_CLASS_$_NSOpenGLContext",
                    reinterpret_cast<uint64_t>(value.openGLContextClass));
    symbols.emplace("_OBJC_CLASS_$_NSViewController",
                    reinterpret_cast<uint64_t>(value.viewControllerClass));
    symbols.emplace("_OBJC_CLASS_$_NSWindowController",
                    reinterpret_cast<uint64_t>(value.windowControllerClass));
    symbols.emplace("_OBJC_CLASS_$_NSSavePanel",
                    reinterpret_cast<uint64_t>(value.savePanelClass));
    symbols.emplace("_OBJC_CLASS_$_NSRunningApplication",
                    reinterpret_cast<uint64_t>(value.runningApplicationClass));
    symbols.emplace("_OBJC_METACLASS_$_NSView",
                    reinterpret_cast<uint64_t>(objc::nativeMetaClass("NSView")));
    symbols.emplace("_OBJC_METACLASS_$_NSViewController",
                    reinterpret_cast<uint64_t>(objc::nativeMetaClass("NSViewController")));
    symbols.emplace("_OBJC_METACLASS_$_NSWindowController",
                    reinterpret_cast<uint64_t>(objc::nativeMetaClass("NSWindowController")));
    symbols.emplace("_OBJC_METACLASS_$_NSSavePanel",
                    reinterpret_cast<uint64_t>(objc::nativeMetaClass("NSSavePanel")));
    symbols.emplace("_OBJC_METACLASS_$_NSRunningApplication",
                    reinterpret_cast<uint64_t>(objc::nativeMetaClass("NSRunningApplication")));
    for (const auto& [className, genericClass] : value.genericClasses) {
        symbols.emplace("_OBJC_CLASS_$_" + className,
                        reinterpret_cast<uint64_t>(genericClass));
    }
    return core::Status::ok();
}

uint64_t win32AppKitApplicationSlot() noexcept {
    return reinterpret_cast<uint64_t>(&state().applicationObject);
}

namespace {

std::mutex gAppKitRuntimeMutex;
Win32AppKitGuestFunctionInvoker gAppKitGuestInvoker;
std::string gAppKitBundlePath;

Win32AppKitGuestFunctionInvoker appKitGuestInvoker() {
    std::lock_guard lock(gAppKitRuntimeMutex);
    return gAppKitGuestInvoker;
}

std::string appKitBundlePath() {
    std::lock_guard lock(gAppKitRuntimeMutex);
    return gAppKitBundlePath;
}

std::string readBundleInfoPlistString(std::string_view key) {
    const std::string bundlePath = appKitBundlePath();
    if (bundlePath.empty()) return {};
    std::filesystem::path path(bundlePath);
    path /= "Contents";
    path /= "Info.plist";
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return {};
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(stream)),
                               std::istreambuf_iterator<char>());
    if (bytes.empty()) return {};
    core::PropertyListValue parsed;
    if (!core::parseBinaryPropertyList(bytes, parsed)) return {};
    const auto* dictionary = parsed.dictionary();
    if (dictionary == nullptr) return {};
    return core::propertyListString(*dictionary, key);
}

std::string findMainNibPath(std::string_view nibName) {
    const std::string bundlePath = appKitBundlePath();
    if (bundlePath.empty() || nibName.empty()) return {};
    const std::string filename = std::string(nibName) + ".nib";
    const std::filesystem::path resources =
        std::filesystem::path(bundlePath) / "Contents" / "Resources";
    std::error_code error;
    if (!std::filesystem::is_directory(resources, error)) return {};
    std::filesystem::recursive_directory_iterator iterator(resources, error);
    if (error) return {};
    for (const auto& entry : iterator) {
        if (!entry.is_regular_file(error)) continue;
        if (entry.path().filename().string() == filename) {
            return entry.path().string();
        }
    }
    return {};
}

std::string discoverDelegateClassName(const std::string& nibPath) {
    if (nibPath.empty()) return {};
    std::ifstream stream(std::filesystem::u8path(nibPath), std::ios::binary);
    if (!stream) return {};
    std::vector<char> bytes((std::istreambuf_iterator<char>(stream)),
                            std::istreambuf_iterator<char>());
    std::vector<std::string> candidates;
    for (size_t index = 0; index < bytes.size();) {
        if (bytes[index] < 0x21 || bytes[index] > 0x7e) {
            ++index;
            continue;
        }
        size_t end = index;
        while (end < bytes.size() && bytes[end] >= 0x21 && bytes[end] <= 0x7e) {
            ++end;
        }
        if (end - index >= 4) {
            std::string candidate(bytes.data() + index, end - index);
            if (candidate.find(' ') == std::string::npos) {
                candidates.push_back(std::move(candidate));
            }
        }
        index = end + 1;
    }
    const uint64_t willFinish =
        objc::internSelector("applicationWillFinishLaunching:");
    const uint64_t didFinish =
        objc::internSelector("applicationDidFinishLaunching:");
    for (const auto& candidate : candidates) {
        void* cls = objc::nativeClass(candidate);
        if (cls == nullptr) continue;
        const uint64_t clsToken = reinterpret_cast<uint64_t>(cls);
        if (objc::windowsClassInstancesRespondToSelector(clsToken, willFinish) ||
            objc::windowsClassInstancesRespondToSelector(clsToken, didFinish)) {
            return candidate;
        }
    }
    return {};
}

core::Status invokeGuestInstanceNoArgs(uint64_t classToken, uint64_t receiver,
                                       std::string_view name,
                                       uint64_t& result) {
    result = receiver;
    if (classToken == 0 || receiver == 0) return core::Status::ok();
    const uint64_t selector = objc::internSelector(name);
    const auto method = objc::resolveMethod(classToken, selector, false);
    if (!method.has_value() || method->implementation == 0) {
        return core::Status::ok();
    }
    const auto invoker = appKitGuestInvoker();
    if (!invoker) return core::Status::ok();
    std::array<uint64_t, 8> arguments{};
    arguments[0] = receiver;
    arguments[1] = selector;
    uint64_t callResult = 0;
    auto status = invoker(method->implementation, arguments, 2, callResult);
    if (!status) return status;
    if (callResult != 0) result = callResult;
    return core::Status::ok();
}

core::Status sharedDocumentControllerForClass(uint64_t classToken,
                                              uint64_t& result) {
    result = 0;
    if (classToken == 0) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "NSDocumentController shared instance has no class");
    }
    auto& value = state();
    {
        std::lock_guard lock(value.mutex);
        if (const auto found = value.sharedDocumentControllers.find(classToken);
            found != value.sharedDocumentControllers.end()) {
            result = found->second;
            return core::Status::ok();
        }
    }
    uint64_t object = 0;
    if (objc::isWindowsHostClass(reinterpret_cast<void*>(classToken))) {
        void* hostObject = objc::createWindowsHostObject(
            reinterpret_cast<void*>(classToken));
        object = reinterpret_cast<uint64_t>(hostObject);
        if (object == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "could not allocate NSDocumentController");
        }
        auto status = registerObject(object, HostClassKind::Generic);
        if (!status) return status;
    } else {
        object = reinterpret_cast<uint64_t>(
            objc::createWindowsGuestObject(classToken));
        if (object == 0) {
            return core::Status::error(
                core::StatusCode::InternalError,
                "could not allocate guest NSDocumentController subclass");
        }
    }
    uint64_t initialized = object;
    auto status = invokeGuestInstanceNoArgs(classToken, object, "init",
                                            initialized);
    if (!status) return status;
    if (initialized != 0) object = initialized;
    {
        std::lock_guard lock(value.mutex);
        const auto [entry, inserted] =
            value.sharedDocumentControllers.emplace(classToken, object);
        result = entry->second;
    }
    return core::Status::ok();
}

core::Status invokeDelegateMethod(uint64_t receiver, std::string_view name,
                                  uint64_t argument, bool& invoked) {
    invoked = false;
    if (receiver == 0) return core::Status::ok();
    const uint64_t selector = objc::internSelector(name);
    const auto method = objc::resolveWindowsHostMethod(receiver, selector);
    if (!method.has_value() || method->implementation == 0) {
        return core::Status::ok();
    }
    const auto invoker = appKitGuestInvoker();
    if (!invoker) {
        return core::Status::error(
            core::StatusCode::Unsupported,
            "AppKit guest callback invoker is unavailable");
    }
    std::array<uint64_t, 8> arguments{};
    arguments[0] = receiver;
    arguments[1] = selector;
    arguments[2] = argument;
    uint64_t result = 0;
    invoked = true;
    return invoker(method->implementation, arguments, 3, result);
}

}  // namespace

void setWin32AppKitGuestFunctionInvoker(
    Win32AppKitGuestFunctionInvoker invoker) {
    std::lock_guard lock(gAppKitRuntimeMutex);
    gAppKitGuestInvoker = std::move(invoker);
}

void setWin32AppKitBundlePath(std::string path) {
    std::lock_guard lock(gAppKitRuntimeMutex);
    gAppKitBundlePath = std::move(path);
}

core::Status runWin32ApplicationMain(int argc, uint64_t argv, int& exitCode) {
    (void)argc;
    (void)argv;
    const bool trace = std::getenv("MOSAIC_APPKIT_TRACE") != nullptr;
    if (trace) std::fprintf(stderr, "[MosaicAppKit] NSApplicationMain enter\n");
    auto& value = state();
    std::string principalName = readBundleInfoPlistString("NSPrincipalClass");
    if (principalName.empty()) principalName = "NSApplication";
    void* principalClass = objc::nativeClass(principalName);
    if (principalClass == nullptr) principalClass = value.applicationClass;
    if (principalClass != nullptr) {
        uint64_t existingClass = 0;
        const bool existingKnown = value.applicationObject != 0 &&
            objc::windowsHostObjectClass(value.applicationObject, existingClass);
        if (!existingKnown ||
            existingClass != reinterpret_cast<uint64_t>(principalClass)) {
            void* object = objc::createWindowsHostObject(principalClass);
            if (object != nullptr) {
                const uint64_t token = reinterpret_cast<uint64_t>(object);
                if (registerObject(token, HostClassKind::Application)) {
                    value.applicationObject = token;
                }
            }
        }
    }
    HostObject* application = objectForToken(value.applicationObject);
    std::string delegateClassName;
    const std::string nibName = readBundleInfoPlistString("NSMainNibFile");
    if (!nibName.empty()) {
        const std::string nibPath = findMainNibPath(nibName);
        delegateClassName = discoverDelegateClassName(nibPath);
        if (trace) {
            std::fprintf(stderr, "[MosaicAppKit] nib=%s path=%s delegate=%s\n",
                         nibName.c_str(), nibPath.c_str(),
                         delegateClassName.c_str());
        }
    }
    uint64_t delegateToken = 0;
    if (!delegateClassName.empty()) {
        if (void* delegateClass = objc::nativeClass(delegateClassName);
            delegateClass != nullptr) {
            void* delegate = objc::createWindowsHostObject(delegateClass);
            delegateToken = reinterpret_cast<uint64_t>(delegate);
        }
    }
    if (application != nullptr) {
        application->platformView = reinterpret_cast<void*>(delegateToken);
    }
    if (trace) {
        std::fprintf(stderr,
                     "[MosaicAppKit] principal=%s class=%p app=0x%llx delegate=0x%llx\n",
                     principalName.c_str(), principalClass,
                     static_cast<unsigned long long>(value.applicationObject),
                     static_cast<unsigned long long>(delegateToken));
    }
    if (delegateToken != 0) {
        bool invoked = false;
        auto status = invokeDelegateMethod(
            delegateToken, "applicationWillFinishLaunching:", 0, invoked);
        if (!status) return status;
        if (trace) {
            std::fprintf(stderr, "[MosaicAppKit] willFinish invoked=%d\n",
                         invoked ? 1 : 0);
        }
        status = invokeDelegateMethod(
            delegateToken, "applicationDidFinishLaunching:", 0, invoked);
        if (!status) return status;
        if (trace) {
            std::fprintf(stderr, "[MosaicAppKit] didFinish invoked=%d\n",
                         invoked ? 1 : 0);
        }
        status = invokeDelegateMethod(
            delegateToken, "applicationShouldOpenUntitledFile:", 0, invoked);
        if (!status) return status;
        if (trace) {
            std::fprintf(stderr, "[MosaicAppKit] shouldOpenUntitled invoked=%d\n",
                         invoked ? 1 : 0);
        }
    }
    if (trace) {
        std::fprintf(stderr, "[MosaicAppKit] windows=%zu entering event loop\n",
                     platformWindowPresenter().presentedWindowCount());
    }
    platformWindowPresenter().runEventLoop();
    exitCode = 0;
    return core::Status::ok();
}

bool allocateWin32AppKitObject(uint64_t classToken, uint64_t& objectToken) {
    const auto kind = classKindForToken(classToken);
    if (!kind.has_value()) return false;
    auto& value = state();
    if (*kind == HostClassKind::Application) {
        objectToken = value.applicationObject;
        return objectToken != 0;
    }
    if (*kind == HostClassKind::Workspace) {
        objectToken = value.workspaceObject;
        return objectToken != 0;
    }
    if (*kind == HostClassKind::Screen) {
        objectToken = value.screenObject;
        return objectToken != 0;
    }
    void* object = objc::createWindowsHostObject(
        reinterpret_cast<void*>(classToken));
    objectToken = reinterpret_cast<uint64_t>(object);
    const auto status = registerObject(objectToken, *kind);
    return static_cast<bool>(status);
}

core::Status dispatchWin32AppKitMessage(
    exec::AArch64GuestServiceCallFrame& frame, bool& handled) {
    handled = false;
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector = objc::selectorName(frame.generalPurpose[1]);
    auto& presenter = platformWindowPresenter();

    if (const auto kind = classKindForToken(receiver); kind.has_value()) {
        if (*kind == HostClassKind::Application && selector == "sharedApplication") {
            frame.generalPurpose[0] = state().applicationObject;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Workspace && selector == "sharedWorkspace") {
            frame.generalPurpose[0] = state().workspaceObject;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Screen && selector == "mainScreen") {
            frame.generalPurpose[0] = state().screenObject;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Generic) {
            const auto matchesGeneric = [receiver](const char* name) {
                const auto found = state().genericClasses.find(name);
                return found != state().genericClasses.end() &&
                    receiver == reinterpret_cast<uint64_t>(found->second);
            };
            std::string className;
            if (objc::windowsRuntimeClassName(receiver, className) &&
                className == "NSDocumentController" &&
                selector == "sharedDocumentController") {
                uint64_t objectToken = 0;
                auto status = sharedDocumentControllerForClass(receiver,
                                                                objectToken);
                if (!status) return status;
                frame.generalPurpose[0] = objectToken;
                handled = true;
                return core::Status::ok();
            }
            if ((matchesGeneric("NSColor") && selector == "blackColor") ||
                (matchesGeneric("NSFont") && selector == "systemFontOfSize:")) {
                uint64_t objectToken = 0;
                if (!allocateWin32AppKitObject(receiver, objectToken))
                    return core::Status::error(core::StatusCode::InternalError,
                                               "could not allocate AppKit generic object");
                frame.generalPurpose[0] = objectToken;
                handled = true;
                return core::Status::ok();
            }
        }
        if (*kind == HostClassKind::TextField && selector == "labelWithString:") {
            uint64_t objectToken = 0;
            if (!allocateWin32AppKitObject(receiver, objectToken))
                return core::Status::error(core::StatusCode::InternalError, "could not allocate NSTextField");
            auto* object = objectForToken(objectToken);
            object->platformView = presenter.createLabel(nullptr);
            object->stringObject = frame.generalPurpose[2];
            if (const auto text = guestConstantString(frame, frame.generalPurpose[2]); text.has_value()) {
                object->stringLength = text->size();
                presenter.setLabelTextUTF8(object->platformView, *text);
            }
            frame.generalPurpose[0] = objectToken;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Alert && selector == "alertWithError:") {
            uint64_t objectToken = 0;
            if (!allocateWin32AppKitObject(receiver, objectToken))
                return core::Status::error(core::StatusCode::InternalError, "could not allocate NSAlert");
            frame.generalPurpose[0] = objectToken;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Button && selector == "buttonWithTitle:target:action:") {
            uint64_t objectToken = 0;
            if (!allocateWin32AppKitObject(receiver, objectToken))
                return core::Status::error(core::StatusCode::InternalError, "could not allocate NSButton");
            auto* object = objectForToken(objectToken);
            object->platformView = presenter.createButton(nullptr, reinterpret_cast<void*>(objectToken));
            if (const auto text = guestConstantString(frame, frame.generalPurpose[2]); text.has_value())
                presenter.setTitleUTF8(object->platformView, *text);
            frame.generalPurpose[0] = objectToken;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::OpenGLContext && selector == "currentContext") {
            frame.generalPurpose[0] = currentOpenGLContext;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::OpenGLContext && selector == "clearCurrentContext") {
            (void)MOSAICAngleClearCurrent(MOSAICGraphicsAPIOpenGL);
            currentOpenGLContext = 0;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Event) {
            if (selector == "modifierFlags" || selector == "pressedMouseButtons" ||
                selector == "buttonState" || selector == "doubleClickInterval" ||
                selector == "currentEvent") {
                frame.generalPurpose[0] = 0;
                handled = true;
                return core::Status::ok();
            }
            if (selector == "mouseLocation") {
                setVectorDouble(frame, 0, 0.0);
                setVectorDouble(frame, 1, 0.0);
                handled = true;
                return core::Status::ok();
            }
        }
        if (*kind == HostClassKind::Window &&
            selector == "setAllowsAutomaticWindowTabbing:") {
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Window &&
            selector == "allowsAutomaticWindowTabbing") {
            frame.generalPurpose[0] = 0;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Window &&
            selector == "standardWindowButton:forStyleMask:") {
            uint64_t button = 0;
            if (!allocateWin32AppKitObject(
                    reinterpret_cast<uint64_t>(state().buttonClass), button))
                return core::Status::error(core::StatusCode::InternalError,
                                           "could not allocate standard NSWindow button");
            auto* hostButton = objectForToken(button);
            hostButton->platformView = presenter.createButton(nullptr, reinterpret_cast<void*>(button));
            presenter.setViewFrame(hostButton->platformView, {0.0, 0.0, 14.0, 14.0});
            frame.generalPurpose[0] = button;
            handled = true;
            return core::Status::ok();
        }
        return core::Status::ok();
    }

    HostObject* object = objectForToken(receiver);
    if (object == nullptr) return core::Status::ok();
    handled = true;
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::OpenGLPixelFormat) {
        auto& semantic = object->pixelFormatSemantic;
        if (selector == "initWithAttributes:") {
            const uint64_t base = frame.generalPurpose[2];
            for (uint32_t index = 0; base != 0 && index < 256;) {
                uint32_t attribute = 0;
                if (!readGuestBytes(frame, base + index * sizeof(uint32_t),
                                    &attribute, sizeof(attribute))) break;
                ++index;
                if (attribute == 0) break;
                int32_t value = 1;
                if (MosaicAppKitOpenGLPixelAttributeConsumesValue(attribute)) {
                    if (index >= 256 ||
                        !readGuestBytes(frame, base + index * sizeof(uint32_t),
                                        &value, sizeof(value))) break;
                    ++index;
                }
                MosaicAppKitOpenGLPixelFormatSet(&semantic, attribute, value);
            }
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "getValues:forAttribute:forVirtualScreen:") {
            const auto attribute = static_cast<uint32_t>(frame.generalPurpose[3]);
            const auto screen = static_cast<int32_t>(frame.generalPurpose[4]);
            const int32_t value = MosaicAppKitOpenGLPixelFormatGet(&semantic, attribute, screen);
            if (!writeGuestBytes(frame, frame.generalPurpose[2], &value, sizeof(value))) {
                return core::Status::error(core::StatusCode::InvalidArgument,
                                           "NSOpenGLPixelFormat output is not writable guest memory");
            }
            return core::Status::ok();
        }
        if (selector == "numberOfVirtualScreens") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "CGLPixelFormatObj") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::OpenGLContext) {
        auto& semantic = object->openGLContextSemantic;
        if (selector == "initWithFormat:shareContext:") {
            uint64_t pixelFormat = frame.generalPurpose[2];
            const uint64_t shareContext = frame.generalPurpose[3];
            if (pixelFormat == 0) {
                if (!allocateWin32AppKitObject(
                        reinterpret_cast<uint64_t>(state().openGLPixelFormatClass), pixelFormat))
                    return core::Status::error(core::StatusCode::InternalError,
                                               "could not allocate default NSOpenGLPixelFormat");
            }
            MosaicAppKitOpenGLContextInit(&semantic, pixelFormat, shareContext);
            MOSAICAngleContext* sharedBackend = nullptr;
            if (auto* shared = objectForToken(shareContext); shared != nullptr &&
                shared->kind == HostClassKind::OpenGLContext)
                sharedBackend = shared->angleContext;
            if (MOSAICAngleProviderIsReady())
                object->angleContext = MOSAICAngleContextCreate(
                    MOSAICGraphicsAPIOpenGL, sharedBackend, 64, 64);
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "pixelFormat") {
            frame.generalPurpose[0] = semantic.pixelFormat;
            return core::Status::ok();
        }
        if (selector == "shareContext") {
            frame.generalPurpose[0] = semantic.shareContext;
            return core::Status::ok();
        }
        if (selector == "setView:") {
            MosaicAppKitOpenGLContextSetView(&semantic, frame.generalPurpose[2]);
            if (object->angleContext != nullptr) {
                if (auto* view = objectForToken(semantic.view); view != nullptr) {
                    const auto bounds = MosaicAppKitViewSemanticBounds(&view->viewSemantic);
                    const uint32_t width = bounds.width > 1.0 ? static_cast<uint32_t>(bounds.width) : 1u;
                    const uint32_t height = bounds.height > 1.0 ? static_cast<uint32_t>(bounds.height) : 1u;
                    (void)MOSAICAngleContextResize(object->angleContext, width, height);
                }
            }
            return core::Status::ok();
        }
        if (selector == "view") {
            frame.generalPurpose[0] = semantic.view;
            return core::Status::ok();
        }
        if (selector == "makeCurrentContext") {
            const bool current = object->angleContext != nullptr &&
                MOSAICAngleContextMakeCurrent(object->angleContext) != 0;
            currentOpenGLContext = current ? receiver : 0;
            return core::Status::ok();
        }
        if (selector == "update") {
            if (object->angleContext != nullptr) {
                if (auto* view = objectForToken(semantic.view); view != nullptr) {
                    const auto bounds = MosaicAppKitViewSemanticBounds(&view->viewSemantic);
                    const uint32_t width = bounds.width > 1.0 ? static_cast<uint32_t>(bounds.width) : 1u;
                    const uint32_t height = bounds.height > 1.0 ? static_cast<uint32_t>(bounds.height) : 1u;
                    (void)MOSAICAngleContextResize(object->angleContext, width, height);
                }
            }
            return core::Status::ok();
        }
        if (selector == "flushBuffer") {
            using FlushFunction = void (*)();
            if (auto* symbol = MOSAICAngleResolveGLSymbol("glFlush"); symbol != nullptr)
                reinterpret_cast<FlushFunction>(symbol)();
            return core::Status::ok();
        }
        if (selector == "setValues:forParameter:") {
            int32_t value = 0;
            if (!readGuestBytes(frame, frame.generalPurpose[2], &value, sizeof(value)))
                return core::Status::error(core::StatusCode::InvalidArgument,
                                           "NSOpenGLContext parameter input is not readable guest memory");
            (void)MosaicAppKitOpenGLContextSetParameter(
                &semantic, static_cast<int64_t>(frame.generalPurpose[3]), value);
            return core::Status::ok();
        }
        if (selector == "getValues:forParameter:") {
            int32_t value = 0;
            if (MosaicAppKitOpenGLContextGetParameter(
                    &semantic, static_cast<int64_t>(frame.generalPurpose[3]), &value) &&
                !writeGuestBytes(frame, frame.generalPurpose[2], &value, sizeof(value)))
                return core::Status::error(core::StatusCode::InvalidArgument,
                                           "NSOpenGLContext parameter output is not writable guest memory");
            return core::Status::ok();
        }
        if (selector == "currentVirtualScreen") {
            frame.generalPurpose[0] = static_cast<uint64_t>(semantic.virtualScreen);
            return core::Status::ok();
        }
        if (selector == "setCurrentVirtualScreen:") {
            (void)MosaicAppKitOpenGLContextSetVirtualScreen(
                &semantic, static_cast<int32_t>(frame.generalPurpose[2]));
            return core::Status::ok();
        }
        if (selector == "clearDrawable") {
            MosaicAppKitOpenGLContextSetView(&semantic, 0);
            return core::Status::ok();
        }
        if (selector == "CGLContextObj") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setFullScreen") return core::Status::ok();
        if (selector == "isCurrentContext") {
            frame.generalPurpose[0] = currentOpenGLContext == receiver;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::Workspace) {
        if (selector == "openURL:" || selector == "openFile:" ||
            selector == "openFile:withApplication:" ||
            selector == "selectFile:inFileViewerRootedAtPath:" ||
            selector == "isFilePackageAtPath:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "iconForFile:" || selector == "iconForContentType:") {
            const auto found = state().genericClasses.find("NSImage");
            if (found == state().genericClasses.end()) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            void* image = objc::createWindowsHostObject(found->second);
            const uint64_t token = reinterpret_cast<uint64_t>(image);
            auto status = registerObject(token, HostClassKind::Generic);
            if (!status) return status;
            frame.generalPurpose[0] = token;
            return core::Status::ok();
        }
        if (selector == "fileLabels" || selector == "fileLabelColors" ||
            selector == "notificationCenter" || selector == "runningApplications" ||
            selector == "frontmostApplication" || selector == "menuBarOwningApplication") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::Alert) {
        if (selector == "setMessageText:") object->messageTextObject = frame.generalPurpose[2];
        else if (selector == "messageText") frame.generalPurpose[0] = object->messageTextObject;
        else if (selector == "setInformativeText:") object->informativeTextObject = frame.generalPurpose[2];
        else if (selector == "informativeText") frame.generalPurpose[0] = object->informativeTextObject;
        else if (selector == "runModal") frame.generalPurpose[0] = 1000;
        else if (selector == "addButtonWithTitle:") {
            uint64_t button = 0;
            if (!allocateWin32AppKitObject(
                    reinterpret_cast<uint64_t>(state().buttonClass), button))
                return core::Status::error(core::StatusCode::InternalError, "could not allocate NSAlert button");
            frame.generalPurpose[0] = button;
        } else handled = false;
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::Application) {
        if (selector == "run") {
            handled = true;
            presenter.runEventLoop();
        } else if (selector == "setDelegate:") {
            handled = true;
            object->platformView = reinterpret_cast<void*>(frame.generalPurpose[2]);
        } else if (selector == "delegate") {
            handled = true;
            frame.generalPurpose[0] = reinterpret_cast<uint64_t>(object->platformView);
        } else if (selector == "activate" ||
                   selector == "activateIgnoringOtherApps:") {
            handled = true;
        } else if (selector == "setActivationPolicy:") {
            handled = true;
            frame.generalPurpose[0] = 1;
        } else if (selector == "isActive") {
            handled = true;
            frame.generalPurpose[0] = 1;
        } else {
            handled = false;
        }
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::Screen && selector == "frame") {
        const int width = GetSystemMetrics(SM_CXSCREEN);
        const int height = GetSystemMetrics(SM_CYSCREEN);
        setVectorRect(frame, {0.0, 0.0,
                              width > 0 ? static_cast<double>(width) : 1280.0,
                              height > 0 ? static_cast<double>(height) : 800.0});
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::View ||
        object->kind == HostClassKind::TextField ||
        object->kind == HostClassKind::Button) {
        auto& semantic = object->viewSemantic;
        if (selector == "initWithFrame:") {
            const auto rect = vectorRect(frame);
            MosaicAppKitViewSemanticSetFrame(&semantic, rect);
            const WindowRect hostRect = platformRect(rect);
            if (object->kind == HostClassKind::TextField)
                object->platformView = presenter.createLabel(nullptr);
            else if (object->kind == HostClassKind::Button)
                object->platformView = presenter.createButton(nullptr, reinterpret_cast<void*>(receiver));
            else
                object->platformView = presenter.createView(hostRect);
            presenter.setViewFrame(object->platformView, hostRect);
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "frame") {
            setVectorRect(frame, MosaicAppKitViewSemanticFrame(&semantic));
            return core::Status::ok();
        }
        if (selector == "setFrame:") {
            const auto rect = vectorRect(frame);
            MosaicAppKitViewSemanticSetFrame(&semantic, rect);
            presenter.setViewFrame(object->platformView, platformRect(rect));
            return core::Status::ok();
        }
        if (selector == "setFrameOrigin:") {
            MosaicAppKitViewSemanticSetFrameOrigin(&semantic, vectorDouble(frame, 0), vectorDouble(frame, 1));
            presenter.setViewFrame(object->platformView, platformRect(MosaicAppKitViewSemanticFrame(&semantic)));
            return core::Status::ok();
        }
        if (selector == "setFrameSize:") {
            MosaicAppKitViewSemanticSetFrameSize(&semantic, vectorDouble(frame, 0), vectorDouble(frame, 1));
            presenter.setViewFrame(object->platformView, platformRect(MosaicAppKitViewSemanticFrame(&semantic)));
            return core::Status::ok();
        }
        if (selector == "bounds" || selector == "visibleRect") {
            setVectorRect(frame, MosaicAppKitViewSemanticBounds(&semantic));
            return core::Status::ok();
        }
        if (selector == "setBounds:") {
            MosaicAppKitViewSemanticSetBounds(&semantic, vectorRect(frame));
            return core::Status::ok();
        }
        if (selector == "convertRectToBacking:" || selector == "convertRectFromBacking:" ||
            selector == "convertRect:toView:" || selector == "convertRect:fromView:") {
            return core::Status::ok();
        }
        if (selector == "convertSizeToBacking:" || selector == "convertSizeFromBacking:") {
            return core::Status::ok();
        }
        if (selector == "addSubview:" || selector == "addSubview:positioned:relativeTo:") {
            if (auto* child = objectForToken(frame.generalPurpose[2]); child != nullptr) {
                MosaicAppKitViewSemanticSetSuperview(&child->viewSemantic, receiver);
                MosaicAppKitViewSemanticSetWindow(&child->viewSemantic,
                                                   MosaicAppKitViewSemanticWindow(&semantic));
                presenter.addSubview(object->platformView, child->platformView);
            }
            return core::Status::ok();
        }
        if (selector == "superview") {
            frame.generalPurpose[0] = MosaicAppKitViewSemanticSuperview(&semantic);
            return core::Status::ok();
        }
        if (selector == "window") {
            frame.generalPurpose[0] = MosaicAppKitViewSemanticWindow(&semantic);
            return core::Status::ok();
        }
        if (selector == "isHidden") {
            frame.generalPurpose[0] = MosaicAppKitViewSemanticIsHidden(&semantic);
            return core::Status::ok();
        }
        if (selector == "setHidden:") {
            MosaicAppKitViewSemanticSetHidden(&semantic, frame.generalPurpose[2] != 0);
            return core::Status::ok();
        }
        if (selector == "wantsLayer") {
            frame.generalPurpose[0] = MosaicAppKitViewSemanticWantsLayer(&semantic);
            return core::Status::ok();
        }
        if (selector == "setWantsLayer:") {
            MosaicAppKitViewSemanticSetWantsLayer(&semantic, frame.generalPurpose[2] != 0);
            return core::Status::ok();
        }
        if (selector == "layer") {
            frame.generalPurpose[0] = MosaicAppKitViewSemanticLayer(&semantic);
            return core::Status::ok();
        }
        if (selector == "setLayer:") {
            MosaicAppKitViewSemanticSetLayer(&semantic, frame.generalPurpose[2]);
            return core::Status::ok();
        }
        if (selector == "wantsBestResolutionOpenGLSurface") {
            frame.generalPurpose[0] = MosaicAppKitViewSemanticBestResolutionOpenGL(&semantic);
            return core::Status::ok();
        }
        if (selector == "setWantsBestResolutionOpenGLSurface:") {
            MosaicAppKitViewSemanticSetBestResolutionOpenGL(&semantic, frame.generalPurpose[2] != 0);
            return core::Status::ok();
        }
        if (selector == "isFlipped") {
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "setNeedsDisplay:" || selector == "setNeedsDisplayInRect:" ||
            selector == "displayIfNeeded" || selector == "addTrackingArea:" ||
            selector == "removeTrackingArea:") {
            return core::Status::ok();
        }
        if (object->kind == HostClassKind::TextField && selector == "setStringValue:") {
            object->stringObject = frame.generalPurpose[2];
            const auto text = guestConstantString(frame, frame.generalPurpose[2]);
            if (text.has_value()) {
                object->stringLength = text->size();
                presenter.setLabelTextUTF8(object->platformView, *text);
            }
            return core::Status::ok();
        }
        if (object->kind == HostClassKind::TextField && selector == "stringValue") {
            frame.generalPurpose[0] = object->stringObject;
            return core::Status::ok();
        }
        if (object->kind == HostClassKind::TextField &&
            (selector == "setEditable:" || selector == "setSelectable:" ||
             selector == "setBezeled:" || selector == "setBordered:" ||
             selector == "setDrawsBackground:" || selector == "setBackgroundColor:" ||
             selector == "setTextColor:" || selector == "setFont:" ||
             selector == "setLineBreakMode:" || selector == "setWraps:" ||
             selector == "setUsesSingleLineMode:" || selector == "setFocusRingType:")) {
            return core::Status::ok();
        }
        if (object->kind == HostClassKind::TextField &&
            selector == "setAttributedStringValue:") {
            return core::Status::ok();
        }
        if (object->kind == HostClassKind::TextField && selector == "setAlignment:") {
            presenter.setLabelAlignment(object->platformView, frame.generalPurpose[2]);
            return core::Status::ok();
        }
        if (object->kind == HostClassKind::Button && selector == "setTitle:") {
            const auto text = guestConstantString(frame, frame.generalPurpose[2]);
            if (text.has_value()) presenter.setTitleUTF8(object->platformView, *text);
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::Generic) {
        if (selector == "initWithString:") {
            object->stringObject = frame.generalPurpose[2];
            const auto text = guestConstantString(frame, frame.generalPurpose[2]);
            object->stringLength = text.has_value() ? text->size() : 0;
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "addAttribute:value:range:") {
            return core::Status::ok();
        }
        if (selector == "length") {
            frame.generalPurpose[0] = object->stringLength;
            return core::Status::ok();
        }
        if (selector == "string" || selector == "mutableString") {
            frame.generalPurpose[0] = object->stringObject;
            return core::Status::ok();
        }
    }
    if (object->kind != HostClassKind::Window) {
        handled = false;
        return core::Status::ok();
    }

    auto& semantic = object->windowSemantic;
    if (selector == "initWithContentRect:styleMask:backing:defer:" ||
        selector == "initWithContentRect:styleMask:backing:defer:screen:" ||
        selector == "initWithContentRect:styleMask:backing:defer:screen:platformWindow:") {
        const auto rect = vectorRect(frame);
        MosaicAppKitWindowSemanticSetContentRect(&semantic, rect);
        MosaicAppKitWindowSemanticSetStyleMask(&semantic, frame.generalPurpose[2]);
        object->platformWindow = presenter.createWindow(platformRect(rect));
        if (object->platformWindow == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Win32 could not create NSWindow host surface");
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "center" || selector == "orderBack:" ||
        selector == "performWindowDragWithEvent:" || selector == "sendEvent:") {
        return core::Status::ok();
    }
    if (selector == "contentView") {
        if (object->contentViewObject == 0) {
            void* view = objc::createWindowsHostObject(state().viewClass);
            object->contentViewObject = reinterpret_cast<uint64_t>(view);
            auto status = registerObject(object->contentViewObject, HostClassKind::View);
            if (!status) return status;
            auto* content = objectForToken(object->contentViewObject);
            content->platformView = presenter.windowContentView(object->platformWindow);
            MosaicAppKitViewSemanticSetWindow(&content->viewSemantic, receiver);
            MosaicAppKitViewSemanticSetFrame(&content->viewSemantic,
                MosaicAppKitWindowSemanticContentRect(&object->windowSemantic));
        }
        frame.generalPurpose[0] = object->contentViewObject;
        return core::Status::ok();
    }
    if (selector == "setContentView:") {
        object->contentViewObject = frame.generalPurpose[2];
        if (auto* content = objectForToken(object->contentViewObject); content != nullptr) {
            if (content->platformView == nullptr)
                content->platformView = presenter.windowContentView(object->platformWindow);
            MosaicAppKitViewSemanticSetWindow(&content->viewSemantic, receiver);
            MosaicAppKitViewSemanticSetFrame(&content->viewSemantic,
                MosaicAppKitWindowSemanticContentRect(&semantic));
        }
        return core::Status::ok();
    }
    if (selector == "setTitle:") {
        const auto title = guestConstantString(frame, frame.generalPurpose[2]);
        if (title.has_value()) presenter.setTitleUTF8(object->platformWindow, *title);
        return core::Status::ok();
    }
    if (selector == "contentRect") {
        setVectorRect(frame, MosaicAppKitWindowSemanticContentRect(&semantic));
        return core::Status::ok();
    }
    if (selector == "frame") {
        setVectorRect(frame, MosaicAppKitWindowSemanticFrame(&semantic));
        return core::Status::ok();
    }
    if (selector == "setFrame:" || selector == "setFrame:display:" ||
        selector == "setFrame:display:animate:") {
        const auto rect = vectorRect(frame);
        MosaicAppKitWindowSemanticSetFrame(&semantic, rect);
        presenter.setWindowFrame(object->platformWindow, platformRect(rect));
        return core::Status::ok();
    }
    if (selector == "backingScaleFactor") {
        setVectorDouble(frame, 0, 1.0);
        return core::Status::ok();
    }
    if (selector == "contentRectForFrameRect:" ||
        selector == "frameRectForContentRect:" ||
        selector == "frameRectForContentRect:styleMask:" ||
        selector == "convertRectToBacking:" ||
        selector == "convertRectToScreen:" ||
        selector == "convertRectFromScreen:") {
        return core::Status::ok();
    }
    if (selector == "makeKeyAndOrderFront:" || selector == "makeKeyWindow" ||
        selector == "orderFrontRegardless" || selector == "orderFront:") {
        MosaicAppKitWindowSemanticOrderFront(&semantic);
        presenter.present(object->platformWindow);
        return core::Status::ok();
    }
    if (selector == "orderOut:" || selector == "close" || selector == "performClose:") {
        MosaicAppKitWindowSemanticOrderOut(&semantic);
        presenter.hide(object->platformWindow);
        return core::Status::ok();
    }
    if (selector == "isVisible") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticIsVisible(&semantic);
        return core::Status::ok();
    }
    if (selector == "isKeyWindow") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticIsKeyWindow(&semantic);
        return core::Status::ok();
    }
    if (selector == "isMainWindow") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticIsMainWindow(&semantic);
        return core::Status::ok();
    }
    if (selector == "releasedWhenClosed") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticReleasedWhenClosed(&semantic);
        return core::Status::ok();
    }
    if (selector == "setReleasedWhenClosed:") {
        MosaicAppKitWindowSemanticSetReleasedWhenClosed(&semantic, frame.generalPurpose[2] != 0);
        return core::Status::ok();
    }
    if (selector == "styleMask") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticStyleMask(&semantic);
        return core::Status::ok();
    }
    if (selector == "setStyleMask:") {
        MosaicAppKitWindowSemanticSetStyleMask(&semantic, frame.generalPurpose[2]);
        return core::Status::ok();
    }
    if (selector == "collectionBehavior") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticCollectionBehavior(&semantic);
        return core::Status::ok();
    }
    if (selector == "setCollectionBehavior:") {
        MosaicAppKitWindowSemanticSetCollectionBehavior(&semantic, frame.generalPurpose[2]);
        return core::Status::ok();
    }
    if (selector == "level") {
        frame.generalPurpose[0] = static_cast<uint64_t>(MosaicAppKitWindowSemanticLevel(&semantic));
        return core::Status::ok();
    }
    if (selector == "setLevel:") {
        MosaicAppKitWindowSemanticSetLevel(&semantic, static_cast<int64_t>(frame.generalPurpose[2]));
        return core::Status::ok();
    }
    if (selector == "hasShadow") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticHasShadow(&semantic);
        return core::Status::ok();
    }
    if (selector == "setHasShadow:") {
        MosaicAppKitWindowSemanticSetHasShadow(&semantic, frame.generalPurpose[2] != 0);
        return core::Status::ok();
    }
    if (selector == "ignoresMouseEvents") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticIgnoresMouseEvents(&semantic);
        return core::Status::ok();
    }
    if (selector == "setIgnoresMouseEvents:") {
        MosaicAppKitWindowSemanticSetIgnoresMouseEvents(&semantic, frame.generalPurpose[2] != 0);
        return core::Status::ok();
    }
    if (selector == "contentMinSize") {
        setVectorSize(frame, MosaicAppKitWindowSemanticContentMinSize(&semantic));
        return core::Status::ok();
    }
    if (selector == "setContentMinSize:") {
        MosaicAppKitWindowSemanticSetContentMinSize(&semantic, vectorSize(frame));
        return core::Status::ok();
    }
    if (selector == "contentMaxSize") {
        setVectorSize(frame, MosaicAppKitWindowSemanticContentMaxSize(&semantic));
        return core::Status::ok();
    }
    if (selector == "setContentMaxSize:") {
        MosaicAppKitWindowSemanticSetContentMaxSize(&semantic, vectorSize(frame));
        return core::Status::ok();
    }
    if (selector == "resizeIncrements") {
        setVectorSize(frame, MosaicAppKitWindowSemanticResizeIncrements(&semantic));
        return core::Status::ok();
    }
    if (selector == "setResizeIncrements:") {
        MosaicAppKitWindowSemanticSetResizeIncrements(&semantic, vectorSize(frame));
        return core::Status::ok();
    }
    if (selector == "alphaValue") {
        setVectorDouble(frame, 0, MosaicAppKitWindowSemanticAlphaValue(&semantic));
        return core::Status::ok();
    }
    if (selector == "setAlphaValue:") {
        MosaicAppKitWindowSemanticSetAlphaValue(&semantic, vectorDouble(frame, 0));
        return core::Status::ok();
    }
    if (selector == "titlebarAppearsTransparent") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticTitlebarAppearsTransparent(&semantic);
        return core::Status::ok();
    }
    if (selector == "setTitlebarAppearsTransparent:") {
        MosaicAppKitWindowSemanticSetTitlebarAppearsTransparent(&semantic, frame.generalPurpose[2] != 0);
        return core::Status::ok();
    }
    if (selector == "representedFilename") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticRepresentedFilename(&semantic);
        return core::Status::ok();
    }
    if (selector == "setRepresentedFilename:" || selector == "setTitleWithRepresentedFilename:") {
        MosaicAppKitWindowSemanticSetRepresentedFilename(&semantic, frame.generalPurpose[2]);
        return core::Status::ok();
    }
    if (selector == "setContentBorderThickness:forEdge:") {
        MosaicAppKitWindowSemanticSetBorderThickness(&semantic, frame.generalPurpose[2],
                                                      vectorDouble(frame, 0));
        return core::Status::ok();
    }
    if (selector == "contentBorderThicknessForEdge:") {
        setVectorDouble(frame, 0, MosaicAppKitWindowSemanticBorderThickness(
                                      &semantic, frame.generalPurpose[2]));
        return core::Status::ok();
    }
    if (selector == "setAutorecalculatesContentBorderThickness:forEdge:") {
        MosaicAppKitWindowSemanticSetBorderAutorecalculates(
            &semantic, frame.generalPurpose[3], frame.generalPurpose[2] != 0);
        return core::Status::ok();
    }
    if (selector == "autorecalculatesContentBorderThicknessForEdge:") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticBorderAutorecalculates(
            &semantic, frame.generalPurpose[2]);
        return core::Status::ok();
    }
    if (selector == "isOpaque" || selector == "canBecomeKeyWindow" ||
        selector == "canBecomeMainWindow") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "backgroundColor") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "firstResponder") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticFirstResponder(&semantic);
        return core::Status::ok();
    }
    if (selector == "setFirstResponder:" || selector == "makeFirstResponder:") {
        MosaicAppKitWindowSemanticSetFirstResponder(&semantic, frame.generalPurpose[2]);
        if (selector == "makeFirstResponder:") frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "windowNumber") {
        frame.generalPurpose[0] = static_cast<uint64_t>(MosaicAppKitWindowSemanticWindowNumber(&semantic));
        return core::Status::ok();
    }
    if (selector == "delegate") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticDelegate(&semantic);
        return core::Status::ok();
    }
    if (selector == "setDelegate:") {
        MosaicAppKitWindowSemanticSetDelegate(&semantic, frame.generalPurpose[2]);
        return core::Status::ok();
    }
    if (selector == "acceptsMouseMovedEvents") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticAcceptsMouseMovedEvents(&semantic);
        return core::Status::ok();
    }
    if (selector == "setAcceptsMouseMovedEvents:") {
        MosaicAppKitWindowSemanticSetAcceptsMouseMovedEvents(&semantic, frame.generalPurpose[2] != 0);
        return core::Status::ok();
    }
    if (selector == "hidesOnDeactivate") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticHidesOnDeactivate(&semantic);
        return core::Status::ok();
    }
    if (selector == "setHidesOnDeactivate:") {
        MosaicAppKitWindowSemanticSetHidesOnDeactivate(&semantic, frame.generalPurpose[2] != 0);
        return core::Status::ok();
    }
    if (selector == "mouseLocationOutsideOfEventStream") {
        setVectorDouble(frame, 0, 0.0);
        setVectorDouble(frame, 1, 0.0);
        return core::Status::ok();
    }
    if (selector == "isMiniaturized") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticIsMiniaturized(&semantic);
        return core::Status::ok();
    }
    if (selector == "miniaturize:") {
        MosaicAppKitWindowSemanticSetMiniaturized(&semantic, 1);
        presenter.minimize(object->platformWindow);
        return core::Status::ok();
    }
    if (selector == "deminiaturize:") {
        MosaicAppKitWindowSemanticSetMiniaturized(&semantic, 0);
        MosaicAppKitWindowSemanticOrderFront(&semantic);
        presenter.restore(object->platformWindow);
        presenter.present(object->platformWindow);
        return core::Status::ok();
    }
    if (selector == "isZoomed") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticIsZoomed(&semantic);
        return core::Status::ok();
    }
    if (selector == "zoom:") {
        MosaicAppKitWindowSemanticToggleZoom(&semantic);
        presenter.setZoomed(object->platformWindow,
                            MosaicAppKitWindowSemanticIsZoomed(&semantic) != 0);
        return core::Status::ok();
    }
    if (selector == "toggleFullScreen:") {
        const bool entering = MosaicAppKitWindowSemanticToggleFullScreen(&semantic) != 0;
        presenter.setFullScreen(object->platformWindow, entering);
        return core::Status::ok();
    }
    if (selector == "sheetParent") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticSheetParent(&semantic);
        return core::Status::ok();
    }
    if (selector == "attachedSheet") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticAttachedSheet(&semantic);
        return core::Status::ok();
    }
    if (selector == "isSheet") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticSheetParent(&semantic) != 0;
        return core::Status::ok();
    }
    if (selector == "beginSheet:completionHandler:" ||
        selector == "beginCriticalSheet:completionHandler:") {
        const uint64_t sheetToken = frame.generalPurpose[2];
        if (auto* sheet = objectForToken(sheetToken); sheet != nullptr &&
            sheet->kind == HostClassKind::Window) {
            MosaicAppKitWindowSemanticAttachSheet(&semantic, sheetToken);
            MosaicAppKitWindowSemanticSetSheetParent(&sheet->windowSemantic, receiver);
            MosaicAppKitWindowSemanticOrderFront(&sheet->windowSemantic);
            presenter.present(sheet->platformWindow);
        }
        return core::Status::ok();
    }
    if (selector == "endSheet:") {
        const uint64_t sheetToken = frame.generalPurpose[2];
        if (MosaicAppKitWindowSemanticAttachedSheet(&semantic) == sheetToken) {
            if (auto* sheet = objectForToken(sheetToken); sheet != nullptr) {
                presenter.hide(sheet->platformWindow);
                MosaicAppKitWindowSemanticOrderOut(&sheet->windowSemantic);
                MosaicAppKitWindowSemanticDetachSheet(&semantic, &sheet->windowSemantic);
            }
        }
        return core::Status::ok();
    }
    if (selector == "parentWindow") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticParentWindow(&semantic);
        return core::Status::ok();
    }
    if (selector == "addChildWindow:ordered:") {
        if (auto* child = objectForToken(frame.generalPurpose[2]); child != nullptr &&
            child->kind == HostClassKind::Window)
            MosaicAppKitWindowSemanticSetParentWindow(&child->windowSemantic, receiver);
        return core::Status::ok();
    }
    if (selector == "removeChildWindow:") {
        if (auto* child = objectForToken(frame.generalPurpose[2]); child != nullptr &&
            child->kind == HostClassKind::Window &&
            MosaicAppKitWindowSemanticParentWindow(&child->windowSemantic) == receiver)
            MosaicAppKitWindowSemanticSetParentWindow(&child->windowSemantic, 0);
        return core::Status::ok();
    }
    if (selector == "childWindows") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "occlusionState") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticIsVisible(&semantic) ? (1ULL << 1) : 0;
        return core::Status::ok();
    }
    if (selector == "worksWhenModal") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "screen") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "standardWindowButton:") {
        uint64_t button = 0;
        if (!allocateWin32AppKitObject(reinterpret_cast<uint64_t>(state().buttonClass), button))
            return core::Status::error(core::StatusCode::InternalError,
                                       "could not allocate standard NSWindow button");
        auto* hostButton = objectForToken(button);
        hostButton->platformView = presenter.createButton(nullptr, reinterpret_cast<void*>(button));
        presenter.setViewFrame(hostButton->platformView, {0.0, 0.0, 14.0, 14.0});
        frame.generalPurpose[0] = button;
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchWin32AppKitSuperMessage(
    exec::AArch64GuestServiceCallFrame& frame, uint64_t superClassToken,
    bool& handled) {
    handled = false;
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector = objc::selectorName(frame.generalPurpose[1]);
    std::string superClassName;
    if (!objc::windowsRuntimeClassName(superClassToken, superClassName)) {
        return core::Status::ok();
    }
    if (superClassName == "NSDocumentController") {
        if (selector == "sharedDocumentController") {
            uint64_t objectToken = 0;
            auto status = sharedDocumentControllerForClass(receiver, objectToken);
            if (!status) return status;
            frame.generalPurpose[0] = objectToken;
            handled = true;
            return core::Status::ok();
        }
        if (selector == "init" || selector == "dealloc" ||
            selector == "release" || selector == "autorelease" ||
            selector == "retain") {
            frame.generalPurpose[0] = receiver;
            handled = true;
            return core::Status::ok();
        }
    }
    return core::Status::ok();
}

}  // namespace mosaic::appkit::detail

#endif
