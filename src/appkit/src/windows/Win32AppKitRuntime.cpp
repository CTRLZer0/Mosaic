// Mosaic — Win32 host objects for the AppKit compatibility surface.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32AppKitRuntime.h"

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "../PlatformWindowPresenter.h"
#include "../../../platform/windows/windowing/Win32WindowPresenter.h"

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
#include <mosaic/appkit/AppKitDrawing.h>
#include <mosaic/appkit/SceneGraphicsContext.h>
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
    uint64_t delegateObject = 0;
    uint64_t contentViewObject = 0;
    uint64_t messageTextObject = 0;
    uint64_t informativeTextObject = 0;
    uint64_t stringObject = 0;
    uint64_t windowObject = 0;
    uint64_t viewObject = 0;
    uint64_t documentObject = 0;
    uint64_t ownerObject = 0;
    uint64_t representedObject = 0;
    uint64_t rootViewObject = 0;
    uint64_t titleObject = 0;
    uint64_t subtitleObject = 0;
    uint64_t accessibilityTitleObject = 0;
    std::optional<std::string> windowTitleText;
    std::optional<std::string> windowSubtitleText;
    uint64_t contentViewControllerObject = 0;
    uint64_t presentedViewControllerObject = 0;
    uint64_t toolbarObject = 0;
    uint64_t backgroundColorObject = 0;
    uint64_t mainMenuObject = 0;
    uint64_t frameAutosaveNameObject = 0;
    uint64_t nibNameObject = 0;
    uint64_t identifierObject = 0;
    uint64_t restorationClassObject = 0;
    uint64_t parentViewControllerObject = 0;
    uint64_t initialFirstResponderObject = 0;
    uint64_t defaultButtonCellObject = 0;
    uint64_t mainWindowObject = 0;
    uint64_t keyWindowObject = 0;
    uint64_t servicesMenuObject = 0;
    uint64_t windowsMenuObject = 0;
    uint64_t helpMenuObject = 0;
    uint64_t applicationIconImageObject = 0;
    uint64_t dockTileObject = 0;
    uint64_t activationPolicy = 0;
    uint64_t windowsArrayObject = 0;
    uint64_t subviewsArrayObject = 0;
    uint64_t arrangedSubviewsArrayObject = 0;
    uint64_t childViewControllersArrayObject = 0;
    uint64_t menuItemsArrayObject = 0;
    uint64_t toolbarItemsArrayObject = 0;
    uint64_t attributedStringObject = 0;
    uint64_t fontObject = 0;
    uint64_t fontNameObject = 0;
    std::string fontFamily;
    int fontWeight = 400;
    uint64_t textColorObject = 0;
    uint64_t targetObject = 0;
    uint64_t actionObject = 0;
    uint64_t graphicsContextHandle = 0;
    uint64_t cgColorHandle = 0;
    uint64_t imageObject = 0;
    uint64_t toolTipObject = 0;
    uint64_t keyEquivalentObject = 0;
    uint64_t submenuObject = 0;
    uint64_t menuObject = 0;
    uint64_t imageNameObject = 0;
    std::vector<uint64_t> applicationWindows;
    std::vector<uint64_t> childViewControllers;
    std::vector<uint64_t> subviewTokens;
    std::vector<uint64_t> arrangedSubviewTokens;
    std::vector<uint64_t> constraintTokens;
    std::vector<uint64_t> menuItemTokens;
    std::vector<uint64_t> toolbarItemTokens;
    std::vector<uint64_t> arrayElements;
    double viewAlphaValue = 1.0;
    double fontSize = 0.0;
    double lineSpacing = 0.0;
    double constraintConstant = 0.0;
    double constraintPriority = 1000.0;
    double constraintMultiplier = 1.0;
    double compressionResistancePriority[2] = {750.0, 750.0};
    double huggingPriority[2] = {250.0, 250.0};
    double colorComponents[4] = {0.0, 0.0, 0.0, 1.0};
    MosaicAppKitSemanticSize preferredContentSize{0.0, 0.0};
    MosaicAppKitSemanticSize imageSize{0.0, 0.0};
    size_t stringLength = 0;
    uint64_t titleVisibility = 0;
    int64_t textAlignment = 0;
    int64_t lineBreakMode = 0;
    int64_t maximumNumberOfLines = 0;
    int64_t bezelStyle = 0;
    int64_t buttonType = 0;
    int64_t controlState = 0;
    int64_t imagePosition = 0;
    int64_t orientation = 0;
    int64_t distribution = 0;
    int64_t displayMode = 0;
    int64_t menuItemState = 0;
    int64_t menuItemTag = 0;
    int64_t menuItemIndentationLevel = 0;
    uint64_t menuItemModifierMask = 0;
    double menuMinimumWidth = 0.0;
    uint8_t translatesAutoresizingMaskIntoConstraints = 1;
    uint8_t drawsBackground = 1;
    uint8_t restorable = 1;
    uint8_t documentEdited = 0;
    uint8_t movableByWindowBackground = 0;
    uint8_t opaque = 1;
    uint8_t autorecalculatesKeyViewLoop = 1;
    uint8_t applicationRunning = 0;
    uint8_t applicationActive = 1;
    uint8_t editable = 1;
    uint8_t selectable = 1;
    uint8_t enabled = 1;
    uint8_t needsDisplay = 0;
    uint8_t needsLayoutFlag = 0;
    uint8_t wantsUpdateLayerFlag = 0;
    uint8_t imageFlipped = 0;
    uint8_t menuItemEnabled = 1;
    uint8_t menuItemHidden = 0;
    uint8_t menuItemSeparator = 0;
    uint8_t menuItemAlternate = 0;
    uint8_t menuItemSectionHeader = 0;
    uint8_t menuAutoenablesItems = 1;
    uint8_t menuShowsStateColumn = 1;
    uint8_t welcomeContentAdded = 0;
    uint8_t graphicsContextFlipped = 0;
    uint8_t drawingView = 0;
    uint8_t allowsUserCustomization = 0;
    uint8_t constraintActive = 0;
    uint8_t isCollectionArray = 0;
    uint8_t isColorObject = 0;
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
    void* hostingControllerClass = nullptr;
    void* hostingViewClass = nullptr;
    void* appKitArrayClass = nullptr;
    uint64_t runningApplicationObject = 0;
    std::unordered_map<std::string, void*> genericClasses;
    std::unordered_map<uint64_t, uint64_t> sharedDocumentControllers;
    uint64_t applicationObject = 0;
    uint64_t workspaceObject = 0;
    uint64_t screenObject = 0;
    uint64_t screensArrayObject = 0;
    int64_t nextWindowNumber = 1;
    std::mutex mutex;
    std::unordered_map<uint64_t, std::unique_ptr<HostObject>> objects;
};

Win32AppKitState& state() {
    static auto* value = new Win32AppKitState;
    return *value;
}

thread_local uint64_t currentOpenGLContext = 0;
uint64_t lastWelcomeControllerToken = 0;
uint64_t lastWelcomeWindowToken = 0;

bool tokenMatchesOrSubclasses(uint64_t token, void* baseClass) {
    if (token == 0 || baseClass == nullptr) return false;
    const uint64_t target = reinterpret_cast<uint64_t>(baseClass);
    uint64_t current = token;
    for (unsigned depth = 0; current != 0 && depth < 128; ++depth) {
        if (current == target) return true;
        const auto superclass = objc::windowsSuperclassToken(current);
        if (!superclass.has_value() || *superclass == 0 ||
            *superclass == current) {
            return false;
        }
        current = *superclass;
    }
    return false;
}

bool receiverClassMatches(uint64_t receiver, void* baseClass) {
    if (receiver == 0 || baseClass == nullptr) return false;
    uint64_t receiverClass = 0;
    if (objc::windowsHostObjectClass(receiver, receiverClass) &&
        tokenMatchesOrSubclasses(receiverClass, baseClass)) {
        return true;
    }
    if (objc::windowsObjectClassToken(receiver, receiverClass) &&
        tokenMatchesOrSubclasses(receiverClass, baseClass)) {
        return true;
    }
    return false;
}

bool receiverIsAttributedString(uint64_t receiver) {
    const auto& classes = state().genericClasses;
    if (const auto found = classes.find("NSMutableAttributedString");
        found != classes.end() &&
        receiverClassMatches(receiver, found->second)) {
        return true;
    }
    uint64_t receiverClass = 0;
    if (!objc::windowsHostObjectClass(receiver, receiverClass) &&
        !objc::windowsObjectClassToken(receiver, receiverClass)) {
        return false;
    }
    for (unsigned depth = 0; receiverClass != 0 && depth < 128; ++depth) {
        std::string className;
        if (objc::windowsRuntimeClassName(receiverClass, className) &&
            (className == "NSAttributedString" ||
             className == "NSMutableAttributedString")) {
            return true;
        }
        const auto superclass = objc::windowsSuperclassToken(receiverClass);
        if (!superclass.has_value() || *superclass == 0 ||
            *superclass == receiverClass) {
            break;
        }
        receiverClass = *superclass;
    }
    return false;
}

std::optional<HostClassKind> appKitClassKindForToken(uint64_t token) {
    auto& value = state();
    const auto matches = [token](void* baseClass) {
        return tokenMatchesOrSubclasses(token, baseClass);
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
    return std::nullopt;
}

std::optional<HostClassKind> fallbackAppKitClassKindForToken(uint64_t token) {
    std::string className;
    if (!objc::windowsRuntimeClassName(token, className) || className.empty()) {
        return std::nullopt;
    }
    // Never silently reclassify Mosaic's own host infrastructure or arbitrary
    // non-AppKit classes; this fallback only covers unrecognized AppKit class
    // tokens by their public class-name shape.
    if (className.rfind("NSMosaic", 0) == 0) return std::nullopt;
    const auto endsWith = [&className](std::string_view suffix) {
        return className.size() >= suffix.size() &&
            className.compare(className.size() - suffix.size(), suffix.size(),
                              suffix) == 0;
    };
    if (className == "NSWorkspace") return HostClassKind::Workspace;
    if (className.find("Window") != std::string::npos &&
        className.find("Controller") == std::string::npos) {
        return HostClassKind::Window;
    }
    if (endsWith("View") || className == "NSText") {
        return HostClassKind::View;
    }
    if (className.rfind("NS", 0) == 0 &&
        className.find("Mosaic") == std::string::npos) {
        return HostClassKind::Generic;
    }
    return std::nullopt;
}

std::optional<HostClassKind> classKindForToken(uint64_t token) {
    if (auto kind = appKitClassKindForToken(token); kind.has_value()) {
        return kind;
    }
    if (objc::isWindowsHostClass(reinterpret_cast<void*>(token))) {
        return HostClassKind::Generic;
    }
    if (auto fallback = fallbackAppKitClassKindForToken(token);
        fallback.has_value()) {
        return fallback;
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

const exec::AArch64GuestMemoryRegion* findGuestBytesRegion(
    const exec::AArch64GuestServiceCallFrame& frame, uint64_t address,
    size_t size, exec::GuestMemoryAccess required) {
    const auto& memory = frame.memory;
    const auto matches = [&](const exec::AArch64GuestMemoryRegion& region) {
        if (region.hostBase == nullptr ||
            !exec::hasAccess(region.access, required) ||
            address < region.guestBase) {
            return false;
        }
        const uint64_t offset = address - region.guestBase;
        return offset <= region.size &&
               size <= region.size - static_cast<size_t>(offset);
    };
    if (frame.memorySortedDisjoint && memory.size() > 8) {
        const auto next = std::upper_bound(
            memory.begin(), memory.end(), address,
            [](uint64_t value, const exec::AArch64GuestMemoryRegion& region) {
                return value < region.guestBase;
            });
        if (next == memory.begin()) return nullptr;
        const auto& candidate = *(next - 1);
        return matches(candidate) ? &candidate : nullptr;
    }
    for (const auto& region : memory) {
        if (matches(region)) return &region;
    }
    return nullptr;
}

bool readGuestBytes(const exec::AArch64GuestServiceCallFrame& frame,
                    uint64_t address, void* out, size_t size) {
    const auto* region = findGuestBytesRegion(
        frame, address, size, exec::GuestMemoryAccess::Read);
    if (region == nullptr) return false;
    std::memcpy(out,
                region->hostBase + static_cast<size_t>(
                    address - region->guestBase),
                size);
    return true;
}

bool writeGuestBytes(exec::AArch64GuestServiceCallFrame& frame,
                     uint64_t address, const void* source, size_t size) {
    const auto* region = findGuestBytesRegion(
        frame, address, size, exec::GuestMemoryAccess::Write);
    if (region == nullptr) return false;
    std::memcpy(region->hostBase + static_cast<size_t>(
                    address - region->guestBase),
                source, size);
    return true;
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
    {
        const auto [entry, inserted] =
            value.objects.emplace(objectToken, std::move(object));
        if (inserted && kind == HostClassKind::Window) {
            const auto application = value.objects.find(value.applicationObject);
            if (application != value.objects.end() &&
                application->second != nullptr &&
                application->second->kind == HostClassKind::Application) {
                auto& windows = application->second->applicationWindows;
                if (std::find(windows.begin(), windows.end(), objectToken) ==
                    windows.end()) {
                    windows.push_back(objectToken);
                }
            }
        }
    }
    return core::Status::ok();
}

void bindPlatformSemantic(uint64_t objectToken, const HostObject* object) {
    if (objectToken == 0 || object == nullptr || object->platformView == nullptr) {
        return;
    }
    platformWindowPresenter().bindSemanticHandle(object->platformView,
                                                 objectToken);
}

void unregisterObject(uint64_t objectToken) {
    if (objectToken == 0) return;
    auto& value = state();
    std::lock_guard lock(value.mutex);
    value.objects.erase(objectToken);
}

core::Status ensureWindowPlatformSurface(HostObject* window,
                                         bool initializeDefault) {
    if (window == nullptr || window->kind != HostClassKind::Window ||
        window->platformWindow != nullptr) {
        return core::Status::ok();
    }
    auto& semantic = window->windowSemantic;
    auto rect = MosaicAppKitWindowSemanticContentRect(&semantic);
    if (initializeDefault && (rect.width <= 0.0 || rect.height <= 0.0)) {
        rect = {80.0, 80.0, 640.0, 480.0};
        MosaicAppKitWindowSemanticSetContentRect(&semantic, rect);
    }
    window->platformWindow =
        platformWindowPresenter().createWindow(platformRect(rect));
    if (window->platformWindow == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Win32 could not create NSWindow host surface");
    }
    if (window->windowTitleText.has_value()) {
        platformWindowPresenter().setTitleUTF8(window->platformWindow,
                                               *window->windowTitleText);
    }
    return core::Status::ok();
}

core::Status ensureExportedHostClass(std::string_view name,
                                     std::string_view superclass,
                                     std::map<std::string, uint64_t>& symbols,
                                     void** slot = nullptr) {
    void* cls = nullptr;
    auto status = ensureClass(name, superclass, cls);
    if (!status) return status;
    if (!cls) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 could not allocate AppKit host class");
    }
    if (slot != nullptr) *slot = cls;
    symbols.emplace("_OBJC_CLASS_$_" + std::string(name),
                    reinterpret_cast<uint64_t>(cls));
    if (void* meta = objc::nativeMetaClass(name); meta != nullptr) {
        symbols.emplace("_OBJC_METACLASS_$_" + std::string(name),
                        reinterpret_cast<uint64_t>(meta));
    }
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
    // NSView implements -layout on macOS. Tooling such as DVTFoundation's
    // DVTReplaceMethodPrimitive requires the inherited method to exist before
    // it can swizzle layout on AppKit subclasses (for example NSBannerView).
    status = objc::addWindowsHostMethodStub(
        value.viewClass, false, objc::internSelector("layout"), "v@:", false);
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
    status = ensureExportedHostClass("NSOpenPanel", "NSSavePanel", symbols);
    if (!status) return status;
    status = ensureClass("NSRunningApplication", "NSObject",
                         value.runningApplicationClass);
    if (!status) return status;
    status = ensureExportedHostClass("NSHostingController", "NSViewController",
                                     symbols, &value.hostingControllerClass);
    if (!status) return status;
    status = ensureExportedHostClass("NSHostingView", "NSView", symbols,
                                     &value.hostingViewClass);
    if (!status) return status;
    struct ExtraClassSpec {
        const char* name;
        const char* superclass;
    };
    const std::array<ExtraClassSpec, 16> extraViewClasses{{
        {"NSBannerView", "NSView"},
        {"NSStackView", "NSView"},
        {"NSVisualEffectView", "NSView"},
        {"NSBox", "NSView"},
        {"NSScrollView", "NSView"},
        {"NSTableView", "NSView"},
        {"NSOutlineView", "NSTableView"},
        {"NSCollectionView", "NSView"},
        {"NSTabView", "NSView"},
        {"NSSplitView", "NSView"},
        {"NSProgressIndicator", "NSView"},
        {"NSSearchField", "NSTextField"},
        {"NSPopUpButton", "NSButton"},
        {"NSComboBox", "NSView"},
        {"NSImageView", "NSView"},
        {"NSTextView", "NSView"},
    }};
    for (const auto& spec : extraViewClasses) {
        status = ensureExportedHostClass(spec.name, spec.superclass, symbols);
        if (!status) return status;
    }
    status = ensureExportedHostClass("NSText", "NSView", symbols);
    if (!status) return status;
    status = ensureClass("NSMosaicAppKitArray", "NSObject", value.appKitArrayClass);
    if (!status) return status;

    const std::array<ExtraClassSpec, 20> genericClassSpecs{{
        {"NSAttributedString", "NSObject"},
        {"NSMutableAttributedString", "NSAttributedString"},
        {"NSBitmapImageRep", "NSObject"},
        {"NSColor", "NSObject"},
        {"NSColorSpace", "NSObject"},
        {"NSFont", "NSObject"},
        {"NSFontManager", "NSObject"},
        {"NSGraphicsContext", "NSObject"},
        {"NSImage", "NSObject"},
        {"NSImageSymbolConfiguration", "NSObject"},
        {"NSParagraphStyle", "NSObject"},
        {"NSMutableParagraphStyle", "NSParagraphStyle"},
        {"NSLayoutConstraint", "NSObject"},
        {"NSToolbar", "NSObject"},
        {"NSToolbarItem", "NSObject"},
        {"NSMenu", "NSObject"},
        {"NSMenuItem", "NSObject"},
        {"NSPageLayout", "NSObject"},
        {"NSPrintInfo", "NSObject"},
        {"NSPrintPanel", "NSObject"},
    }};
    for (const auto& spec : genericClassSpecs) {
        void* genericClass = nullptr;
        status = ensureExportedHostClass(spec.name, spec.superclass, symbols,
                                         &genericClass);
        if (!status) return status;
        value.genericClasses.emplace(spec.name, genericClass);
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
Win32AppKitGuestFunctionVectorInvoker gAppKitGuestVectorInvoker;
std::string gAppKitBundlePath;
thread_local uint64_t gCurrentNSGraphicsContextToken = 0;

Win32AppKitGuestFunctionVectorInvoker appKitGuestVectorInvoker() {
    std::lock_guard lock(gAppKitRuntimeMutex);
    return gAppKitGuestVectorInvoker;
}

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
        auto status = registerObject(object, HostClassKind::Generic);
        if (!status) return status;
    }
    {
        std::lock_guard lock(value.mutex);
        const auto [entry, inserted] =
            value.sharedDocumentControllers.emplace(classToken, object);
        if (!inserted && entry->second != 0) {
            result = entry->second;
            return core::Status::ok();
        }
    }
    uint64_t initialized = object;
    auto status = invokeGuestInstanceNoArgs(classToken, object, "init",
                                            initialized);
    if (!status) {
        std::lock_guard lock(value.mutex);
        if (const auto found = value.sharedDocumentControllers.find(classToken);
            found != value.sharedDocumentControllers.end() &&
            found->second == object) {
            value.sharedDocumentControllers.erase(found);
        }
        return status;
    }
    if (initialized != 0) object = initialized;
    {
        std::lock_guard lock(value.mutex);
        auto found = value.sharedDocumentControllers.find(classToken);
        if (found == value.sharedDocumentControllers.end()) {
            value.sharedDocumentControllers.emplace(classToken, object);
        } else {
            found->second = object;
        }
        result = object;
    }
    return core::Status::ok();
}

core::Status invokeDelegateMethod(uint64_t receiver, std::string_view name,
                                  uint64_t argument, bool& invoked,
                                  uint64_t* outResult = nullptr) {
    invoked = false;
    if (outResult != nullptr) *outResult = 0;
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
    auto status = invoker(method->implementation, arguments, 3, result);
    if (!status) return status;
    if (outResult != nullptr) *outResult = result;
    return core::Status::ok();
}

}  // namespace

void setWin32AppKitGuestFunctionInvoker(
    Win32AppKitGuestFunctionInvoker invoker) {
    std::lock_guard lock(gAppKitRuntimeMutex);
    gAppKitGuestInvoker = std::move(invoker);
}

void setWin32AppKitGuestFunctionVectorInvoker(
    Win32AppKitGuestFunctionVectorInvoker invoker) {
    std::lock_guard lock(gAppKitRuntimeMutex);
    gAppKitGuestVectorInvoker = std::move(invoker);
}

void setWin32AppKitBundlePath(std::string path) {
    std::lock_guard lock(gAppKitRuntimeMutex);
    gAppKitBundlePath = std::move(path);
}

core::Status invokeWin32AppKitAction(uint64_t target, uint64_t action,
                                     uint64_t sender) {
    if (action == 0) return core::Status::ok();
    const auto invokeOn = [&](uint64_t receiver, bool& invoked) -> core::Status {
        invoked = false;
        if (receiver == 0) return core::Status::ok();
        const auto invoker = appKitGuestInvoker();
        if (!invoker) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "AppKit action invoker is unavailable");
        }
        std::optional<objc::ObjectiveCMethodResolution> method =
            objc::resolveWindowsHostMethod(receiver, action);
        uint64_t implementation = 0;
        if (method.has_value() && method->implementation != 0 &&
            !method->hostDispatch) {
            implementation = method->implementation;
        } else {
            uint64_t classToken = 0;
            if (objc::windowsObjectClassToken(receiver, classToken) &&
                classToken != 0) {
                const auto guestMethod =
                    objc::resolveMethod(classToken, action, false);
                if (guestMethod.has_value() &&
                    guestMethod->implementation != 0 &&
                    guestMethod->blockImplementation == 0) {
                    implementation = guestMethod->implementation;
                }
            }
        }
        if (implementation == 0) return core::Status::ok();
        std::array<uint64_t, 8> arguments{};
        arguments[0] = receiver;
        arguments[1] = action;
        arguments[2] = sender;
        uint64_t result = 0;
        const auto status = invoker(implementation, arguments, 3, result);
        if (!status) return status;
        invoked = true;
        return core::Status::ok();
    };
    bool invoked = false;
    if (target != 0) {
        return invokeOn(target, invoked);
    }
    // Nil-target actions walk a reduced responder chain: key/main window,
    // application, then application delegate.
    auto* application = objectForToken(state().applicationObject);
    std::vector<uint64_t> candidates;
    if (application != nullptr && application->kind == HostClassKind::Application) {
        if (application->keyWindowObject != 0)
            candidates.push_back(application->keyWindowObject);
        if (application->mainWindowObject != 0)
            candidates.push_back(application->mainWindowObject);
        if (state().applicationObject != 0)
            candidates.push_back(state().applicationObject);
        if (application->delegateObject != 0)
            candidates.push_back(application->delegateObject);
    }
    for (const uint64_t candidate : candidates) {
        auto status = invokeOn(candidate, invoked);
        if (!status) return status;
        if (invoked) break;
    }
    return core::Status::ok();
}

void handleWin32PresenterEvent(const Win32WindowEvent& event) {
    if (event.type != Win32WindowEventType::Click || event.sceneTag == 0) {
        return;
    }
    auto* object = objectForToken(event.sceneTag);
    if (object == nullptr) return;
    if (object->kind == HostClassKind::Button && object->enabled != 0) {
        (void)invokeWin32AppKitAction(object->targetObject,
                                      object->actionObject, event.sceneTag);
    }
}

core::Status runWin32ApplicationMain(int argc, uint64_t argv, int& exitCode) {
    (void)argc;
    (void)argv;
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
    }
    uint64_t delegateToken = 0;
    if (!delegateClassName.empty()) {
        if (void* delegateClass = objc::nativeClass(delegateClassName);
            delegateClass != nullptr) {
            void* delegate = objc::createWindowsHostObject(delegateClass);
            delegateToken = reinterpret_cast<uint64_t>(delegate);
            if (delegateToken != 0) {
                auto status = registerObject(delegateToken, HostClassKind::Generic);
                if (!status) return status;
            }
        }
    }
    if (application != nullptr) {
        application->delegateObject = delegateToken;
    }
    if (delegateToken != 0) {
        bool invoked = false;
        auto status = invokeDelegateMethod(
            delegateToken, "applicationWillFinishLaunching:", 0, invoked);
        if (!status) return status;
        status = invokeDelegateMethod(
            delegateToken, "applicationDidFinishLaunching:", 0, invoked);
        if (!status) return status;
        // The host suppresses modal terminate requests from Xcode's plugin
        // load-error handler so startup can continue. That handler marks the
        // delegate applicationIsTerminatingDuringLaunch before calling
        // terminate:, which in a real AppKit process would exit and therefore
        // leave the flag set. If the guest is still alive, clear the flag the
        // same way a completed launch experience would before asking for the
        // untitled/welcome document.
        {
            bool terminatingInvoked = false;
            uint64_t terminating = 0;
            auto probeStatus = invokeDelegateMethod(
                delegateToken, "applicationIsTerminatingDuringLaunch", 0,
                terminatingInvoked, &terminating);
            if (!probeStatus) return probeStatus;
            if (terminatingInvoked && (terminating & 1U) != 0) {
                bool setInvoked = false;
                uint64_t ignored = 0;
                auto setStatus = invokeDelegateMethod(
                    delegateToken, "setApplicationIsTerminatingDuringLaunch:",
                    0, setInvoked, &ignored);
                if (!setStatus) return setStatus;
            }
        }
        uint64_t shouldOpenResult = 1;
        status = invokeDelegateMethod(
            delegateToken, "applicationShouldOpenUntitledFile:",
            value.applicationObject, invoked, &shouldOpenResult);
        if (!status) return status;
        // NSApplication opens an untitled document (or Xcode's welcome
        // window via -applicationOpenUntitledFile:) after launch unless the
        // delegate explicitly declines. Xcode's IDEApplicationController
        // implements the open method rather than the should-open callback.
        if (!invoked || shouldOpenResult != 0) {
            uint64_t openResult = 0;
            status = invokeDelegateMethod(
                delegateToken, "applicationOpenUntitledFile:",
                value.applicationObject, invoked, &openResult);
            if (!status) return status;
        }
    }
    if (auto* application = objectForToken(value.applicationObject);
        application != nullptr &&
        application->kind == HostClassKind::Application) {
        application->applicationRunning = 1;
        application->applicationActive = 1;
    }
    if (auto* api = win32WindowPresenterApi()) {
        api->setEventHook([](const Win32WindowEvent& event) {
            handleWin32PresenterEvent(event);
        });
    }
    platformWindowPresenter().runEventLoop();
    if (auto* api = win32WindowPresenterApi()) {
        api->setEventHook({});
    }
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
    void* object = nullptr;
    if (objc::isWindowsHostClass(reinterpret_cast<void*>(classToken))) {
        object = objc::createWindowsHostObject(
            reinterpret_cast<void*>(classToken));
    } else {
        object = objc::createWindowsGuestObject(classToken);
        if (object == nullptr) {
            object = objc::createWindowsHostObject(
                reinterpret_cast<void*>(classToken));
        }
    }
    objectToken = reinterpret_cast<uint64_t>(object);
    if (objectToken == 0) return false;
    const auto status = registerObject(objectToken, *kind);
    return static_cast<bool>(status);
}

namespace {

core::Status ensureViewControllerView(uint64_t controllerToken,
                                      HostObject* controller,
                                      uint64_t& viewToken) {
    viewToken = 0;
    if (controller == nullptr) return core::Status::ok();
    if (controller->viewObject == 0) {
        void* viewClass = state().viewClass;
        uint64_t controllerClass = 0;
        if (controllerToken != 0 && state().hostingControllerClass != nullptr &&
            objc::windowsHostObjectClass(controllerToken, controllerClass) &&
            tokenMatchesOrSubclasses(controllerClass,
                                     state().hostingControllerClass) &&
            state().hostingViewClass != nullptr) {
            viewClass = state().hostingViewClass;
        }
        uint64_t allocated = 0;
        if (!allocateWin32AppKitObject(
                reinterpret_cast<uint64_t>(viewClass), allocated)) {
            return core::Status::error(
                core::StatusCode::InternalError,
                "could not allocate NSViewController view");
        }
        controller->viewObject = allocated;
    }
    viewToken = controller->viewObject;
    return core::Status::ok();
}

void detachWindowContentView(uint64_t contentToken) {
    if (contentToken == 0) return;
    auto* content = objectForToken(contentToken);
    if (content == nullptr) return;
    MosaicAppKitViewSemanticSetWindow(&content->viewSemantic, 0);
    MosaicAppKitViewSemanticSetSuperview(&content->viewSemantic, 0);
}

core::Status attachWindowContentView(uint64_t windowToken, HostObject* window,
                                     uint64_t contentToken,
                                     bool attachExistingPlatformView,
                                     bool updateFrame) {
    if (window == nullptr || window->kind != HostClassKind::Window) {
        return core::Status::ok();
    }
    auto status = ensureWindowPlatformSurface(window, true);
    if (!status) return status;
    auto* content = objectForToken(contentToken);
    if (content == nullptr) return core::Status::ok();
    auto& presenter = platformWindowPresenter();
    if (content->platformView == nullptr) {
        content->platformView =
            presenter.windowContentView(window->platformWindow);
    } else if (attachExistingPlatformView && window->platformWindow != nullptr &&
               content->platformView != window->platformWindow) {
        presenter.addSubview(window->platformWindow, content->platformView);
    }
    bindPlatformSemantic(contentToken, content);
    MosaicAppKitViewSemanticSetWindow(&content->viewSemantic, windowToken);
    if (updateFrame) {
        MosaicAppKitViewSemanticSetFrame(
            &content->viewSemantic,
            MosaicAppKitWindowSemanticContentRect(&window->windowSemantic));
    }
    return core::Status::ok();
}

core::Status ensureWindowContentView(HostObject* window, uint64_t windowToken) {
    if (window == nullptr || window->kind != HostClassKind::Window) {
        return core::Status::ok();
    }
    bool linkChanged = false;
    if (window->contentViewControllerObject != 0) {
        auto* controller = objectForToken(window->contentViewControllerObject);
        if (controller != nullptr &&
            receiverClassMatches(window->contentViewControllerObject,
                                 state().viewControllerClass)) {
            uint64_t controllerView = 0;
            auto status = ensureViewControllerView(
                window->contentViewControllerObject, controller, controllerView);
            if (!status) return status;
            if (controllerView != 0) {
                if (window->contentViewObject != controllerView) {
                    if (window->contentViewObject != 0) {
                        detachWindowContentView(window->contentViewObject);
                    }
                    window->contentViewObject = controllerView;
                    linkChanged = true;
                }
            }
        }
    }
    if (window->contentViewObject == 0) {
        void* view = objc::createWindowsHostObject(state().viewClass);
        const uint64_t token = reinterpret_cast<uint64_t>(view);
        if (token == 0) {
            return core::Status::error(
                core::StatusCode::InternalError,
                "could not allocate NSWindow content view");
        }
        auto status = registerObject(token, HostClassKind::View);
        if (!status) return status;
        window->contentViewObject = token;
        linkChanged = true;
    }
    if (linkChanged) {
        return attachWindowContentView(windowToken, window,
                                       window->contentViewObject, true, true);
    }
    auto* content = objectForToken(window->contentViewObject);
    if (content != nullptr && content->platformView == nullptr) {
        auto status = ensureWindowPlatformSurface(window, true);
        if (!status) return status;
        content->platformView =
            platformWindowPresenter().windowContentView(window->platformWindow);
        bindPlatformSemantic(window->contentViewObject, content);
        if (MosaicAppKitViewSemanticWindow(&content->viewSemantic) == 0) {
            MosaicAppKitViewSemanticSetWindow(&content->viewSemantic,
                                              windowToken);
        }
    }
    return core::Status::ok();
}

core::Status ensureWindowControllerWindow(HostObject* controller,
                                          uint64_t& windowToken) {
    windowToken = 0;
    if (controller == nullptr) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "NSWindowController window has no controller");
    }
    if (controller->windowObject == 0) {
        uint64_t allocated = 0;
        if (!allocateWin32AppKitObject(
                reinterpret_cast<uint64_t>(state().windowClass), allocated)) {
            return core::Status::error(
                core::StatusCode::InternalError,
                "could not allocate NSWindowController window");
        }
        controller->windowObject = allocated;
    }
    windowToken = controller->windowObject;
    auto* window = objectForToken(windowToken);
    if (window != nullptr && window->kind == HostClassKind::Window) {
        auto status = ensureWindowPlatformSurface(window, true);
        if (!status) return status;
        status = ensureWindowContentView(window, windowToken);
        if (!status) return status;
    }
    return core::Status::ok();
}

bool receiverClassNamed(uint64_t receiver, const char* className) {
    const auto& classes = state().genericClasses;
    const auto found = classes.find(className);
    if (found == classes.end() || found->second == nullptr) return false;
    return receiverClassMatches(receiver, found->second);
}

bool classTokenMatchesGeneric(uint64_t classToken, const char* className) {
    const auto& classes = state().genericClasses;
    const auto found = classes.find(className);
    if (found == classes.end() || found->second == nullptr) return false;
    return tokenMatchesOrSubclasses(classToken, found->second);
}

core::Status allocateObjectOfClass(uint64_t classToken, uint64_t& objectToken,
                                  HostObject*& object) {
    object = nullptr;
    objectToken = 0;
    if (!allocateWin32AppKitObject(classToken, objectToken) ||
        objectToken == 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "could not allocate AppKit compatibility object");
    }
    object = objectForToken(objectToken);
    if (object == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "AppKit compatibility object was not registered");
    }
    return core::Status::ok();
}

uint64_t ensureTokenArray(uint64_t& cacheToken,
                          const std::vector<uint64_t>& elements) {
    auto& value = state();
    HostObject* array = cacheToken == 0 ? nullptr : objectForToken(cacheToken);
    if (array == nullptr) {
        if (value.appKitArrayClass == nullptr) return 0;
        void* raw = objc::createWindowsHostObject(value.appKitArrayClass);
        const uint64_t token = reinterpret_cast<uint64_t>(raw);
        if (token == 0) return 0;
        const auto status = registerObject(token, HostClassKind::Generic);
        if (!status) return 0;
        array = objectForToken(token);
        if (array == nullptr) return 0;
        array->isCollectionArray = 1;
        cacheToken = token;
    }
    array->arrayElements = elements;
    return cacheToken;
}

void appendUniqueToken(std::vector<uint64_t>& tokens, uint64_t token) {
    if (token == 0) return;
    if (std::find(tokens.begin(), tokens.end(), token) == tokens.end()) {
        tokens.push_back(token);
    }
}

void eraseToken(std::vector<uint64_t>& tokens, uint64_t token) {
    tokens.erase(std::remove(tokens.begin(), tokens.end(), token),
                 tokens.end());
}

void noteWindowOrderFront(uint64_t windowToken) {
    auto& value = state();
    std::lock_guard lock(value.mutex);
    const auto application = value.objects.find(value.applicationObject);
    if (application == value.objects.end() || application->second == nullptr ||
        application->second->kind != HostClassKind::Application) {
        return;
    }
    application->second->mainWindowObject = windowToken;
    application->second->keyWindowObject = windowToken;
}

void noteWindowOrderOut(uint64_t windowToken) {
    auto& value = state();
    std::lock_guard lock(value.mutex);
    const auto application = value.objects.find(value.applicationObject);
    if (application == value.objects.end() || application->second == nullptr ||
        application->second->kind != HostClassKind::Application) {
        return;
    }
    auto* app = application->second.get();
    const auto replacement = [&]() -> uint64_t {
        for (auto it = app->applicationWindows.rbegin();
             it != app->applicationWindows.rend(); ++it) {
            if (*it == windowToken) continue;
            const auto window = value.objects.find(*it);
            if (window != value.objects.end() && window->second != nullptr &&
                window->second->kind == HostClassKind::Window &&
                MosaicAppKitWindowSemanticIsVisible(
                    &window->second->windowSemantic)) {
                return *it;
            }
        }
        return 0;
    };
    if (app->mainWindowObject == windowToken) {
        app->mainWindowObject = replacement();
    }
    if (app->keyWindowObject == windowToken) {
        app->keyWindowObject = replacement();
    }
}

core::Status setWindowContentViewController(uint64_t windowToken,
                                            HostObject* window,
                                            uint64_t controllerToken) {
    if (window == nullptr || window->kind != HostClassKind::Window) {
        return core::Status::ok();
    }
    window->contentViewControllerObject = controllerToken;
    if (controllerToken == 0) return core::Status::ok();
    if (!receiverClassMatches(controllerToken, state().viewControllerClass)) {
        return core::Status::ok();
    }
    auto* controller = objectForToken(controllerToken);
    if (controller == nullptr) return core::Status::ok();
    uint64_t controllerView = 0;
    auto status =
        ensureViewControllerView(controllerToken, controller, controllerView);
    if (!status) return status;
    if (controllerView == 0) return core::Status::ok();
    if (window->contentViewObject != controllerView) {
        if (window->contentViewObject != 0) {
            detachWindowContentView(window->contentViewObject);
        }
        window->contentViewObject = controllerView;
    }
    return attachWindowContentView(windowToken, window, controllerView, true, true);
}

}  // namespace

uint64_t doubleBits(double value) {
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

core::Status renderViewIntoScene(uint64_t viewToken, HostObject* view,
                                 bool force) {
    if (view == nullptr || view->platformView == nullptr) {
        return core::Status::ok();
    }
    if (!force && view->needsDisplay == 0) return core::Status::ok();
    if (view->drawingView != 0) return core::Status::ok();
    const uint64_t drawSelector = objc::internSelector("drawRect:");
    uint64_t implementation = 0;
    if (const auto method = objc::resolveWindowsHostMethod(viewToken, drawSelector);
        method.has_value() && method->implementation != 0 &&
        !method->hostDispatch && !method->hostStub &&
        method->blockImplementation == 0) {
        implementation = method->implementation;
    } else {
        uint64_t classToken = 0;
        if (!objc::windowsObjectClassToken(viewToken, classToken)) {
            (void)objc::windowsHostObjectClass(viewToken, classToken);
        }
        if (classToken != 0) {
            if (const auto guestMethod =
                    objc::resolveMethod(classToken, drawSelector, false);
                guestMethod.has_value() &&
                guestMethod->implementation != 0 &&
                !guestMethod->hostDispatch && !guestMethod->hostStub &&
                guestMethod->blockImplementation == 0) {
                implementation = guestMethod->implementation;
            }
        }
    }
    if (implementation == 0) {
        view->needsDisplay = 0;
        return core::Status::ok();
    }
    const auto invoker = appKitGuestVectorInvoker();
    if (!invoker) return core::Status::ok();
    void* contextClass = objc::nativeClass("NSGraphicsContext");
    if (contextClass == nullptr) return core::Status::ok();
    uint64_t contextToken = 0;
    HostObject* contextObject = nullptr;
    auto status = allocateObjectOfClass(
        reinterpret_cast<uint64_t>(contextClass), contextToken, contextObject);
    if (!status) return status;
    const SceneGraphicsContext graphicsContext = createSceneGraphicsContext();
    contextObject->graphicsContextHandle = graphicsContext;
    contextObject->graphicsContextFlipped = 1;
    MosaicAppKitSemanticRect rect =
        MosaicAppKitViewSemanticFrame(&view->viewSemantic);
    if (!(rect.width > 0.0) || !(rect.height > 0.0)) {
        rect = MosaicAppKitViewSemanticBounds(&view->viewSemantic);
    }
    auto& presenter = platformWindowPresenter();
    presenter.clearShapes(view->platformView);
    setSceneGraphicsContextTarget(graphicsContext, view->platformView,
                                  rect.height, true);
    const uint64_t previousContext = gCurrentNSGraphicsContextToken;
    const SceneGraphicsContext previousSceneContext =
        currentSceneGraphicsContext();
    gCurrentNSGraphicsContextToken = contextToken;
    setCurrentSceneGraphicsContext(graphicsContext);
    view->drawingView = 1;
    std::array<uint64_t, 8> arguments{};
    arguments[0] = viewToken;
    arguments[1] = drawSelector;
    std::array<std::array<uint64_t, 2>, 8> vectors{};
    vectors[0][0] = doubleBits(rect.x);
    vectors[1][0] = doubleBits(rect.y);
    vectors[2][0] = doubleBits(rect.width);
    vectors[3][0] = doubleBits(rect.height);
    uint64_t result = 0;
    status = invoker(implementation, arguments, 2, vectors, 4, result);
    view->drawingView = 0;
    gCurrentNSGraphicsContextToken = previousContext;
    setCurrentSceneGraphicsContext(previousSceneContext);
    releaseSceneGraphicsContext(graphicsContext);
    unregisterObject(contextToken);
    if (status) view->needsDisplay = 0;
    return status;
}

core::Status dispatchWin32AppKitMessage(
    exec::AArch64GuestServiceCallFrame& frame, bool& handled) {
    handled = false;
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector = objc::selectorName(frame.generalPurpose[1]);
    auto& presenter = platformWindowPresenter();

    if (selector == "presentError:" ||
        selector == "presentError:modalForWindow:delegate:didPresentSelector:contextInfo:") {
        // Host modal error presentation is not implemented; report the error
        // as handled so guest startup/plugin error paths can continue.
        frame.generalPurpose[0] = 1;
        handled = true;
        return core::Status::ok();
    }
    if (selector == "setServicesProvider:") {
        handled = true;
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "servicesProvider") {
        handled = true;
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "registerServicesMenuSendTypes:returnTypes:") {
        handled = true;
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "displayWelcomeViewInWindow:autoClose:" ||
        selector == "displayWelcomeView:inWindow:autoClose:") {
        const uint64_t windowToken = frame.generalPurpose[2];
        lastWelcomeControllerToken = receiver;
        lastWelcomeWindowToken = windowToken;
        if (auto* window = objectForToken(windowToken);
            window != nullptr && window->kind == HostClassKind::Window) {
            window->windowTitleText = "Welcome to Xcode";
            if (window->platformWindow != nullptr) {
                presenter.setTitleUTF8(window->platformWindow,
                                        "Welcome to Xcode");
            }
            auto status = ensureWindowContentView(window, windowToken);
            if (!status) return status;
            if (window->platformWindow != nullptr &&
                window->contentViewObject != 0) {
                if (auto* content = objectForToken(window->contentViewObject);
                    content != nullptr && content->platformView != nullptr &&
                    !window->welcomeContentAdded) {
                    window->welcomeContentAdded = 1;
                    void* contentType = content->platformView;
                    presenter.setViewBackgroundRGBA(
                        contentType, 0.9608, 0.9608, 0.9725, 1.0);

                    auto addLabel = [&](void* parent, std::string_view text,
                                        const WindowRect& frame,
                                        double fontSize, double red,
                                        double green, double blue,
                                        uint64_t alignment)
                        -> void* {
                        void* label = presenter.createLabel(nullptr);
                        if (label == nullptr) return nullptr;
                        presenter.setLabelTextUTF8(label, text);
                        presenter.setLabelFontSize(label, fontSize);
                        presenter.setLabelTextRGBA(label, red, green, blue, 1.0);
                        presenter.setLabelAlignment(label, alignment);
                        presenter.setViewFrame(label, frame);
                        presenter.addSubview(parent, label);
                        return label;
                    };

                    void* card = presenter.createView(
                        {140.0, 60.0, 440.0, 400.0});
                    if (card != nullptr) {
                        presenter.setViewBackgroundRGBA(
                            card, 1.0, 1.0, 1.0, 1.0);
                        presenter.setViewCornerRadius(card, 16.0);
                        presenter.setViewBorderRGBA(
                            card, 0.86, 0.87, 0.90, 1.0, 1.0);
                        presenter.addSubview(contentType, card);

                        void* icon = presenter.createView(
                            {184.0, 34.0, 72.0, 72.0});
                        if (icon != nullptr) {
                            presenter.setViewBackgroundRGBA(
                                icon, 0.0, 0.478, 1.0, 1.0);
                            presenter.setViewCornerRadius(icon, 18.0);
                            presenter.addSubview(card, icon);
                            addLabel(icon, "X", {0.0, 0.0, 72.0, 72.0},
                                     42.0, 1.0, 1.0, 1.0, 2);
                        }
                        addLabel(card, "Welcome to Xcode",
                                 {0.0, 122.0, 440.0, 36.0},
                                 24.0, 0.10, 0.12, 0.16, 2);
                        addLabel(card,
                                 "Create, open, or clone a project.",
                                 {10.0, 164.0, 420.0, 22.0},
                                 13.0, 0.40, 0.43, 0.49, 2);

                        auto addButton = [&](void* parent,
                                             std::string_view title,
                                             double y, bool primary) -> void* {
                            void* button = presenter.createButton(nullptr, nullptr);
                            if (button == nullptr) return nullptr;
                            presenter.setTitleUTF8(button, title);
                            presenter.setViewFrame(
                                button, {70.0, y, 300.0, 42.0});
                            presenter.setViewCornerRadius(button, 8.0);
                            presenter.setLabelAlignment(button, 2);
                            presenter.setLabelFontSize(button, 14.0);
                            if (primary) {
                                presenter.setViewBackgroundRGBA(
                                    button, 0.0, 0.478, 1.0, 1.0);
                                presenter.setLabelTextRGBA(
                                    button, 1.0, 1.0, 1.0, 1.0);
                            } else {
                                presenter.setViewBackgroundRGBA(
                                    button, 0.945, 0.953, 0.973, 1.0);
                                presenter.setViewBorderRGBA(
                                    button, 0.82, 0.84, 0.88, 1.0, 1.0);
                                presenter.setLabelTextRGBA(
                                    button, 0.12, 0.16, 0.22, 1.0);
                            }
                            presenter.addSubview(parent, button);
                            return button;
                        };
                        addButton(card, "Create a New Project", 212.0, true);
                        addButton(card, "Clone an Existing Project", 266.0, false);
                        addButton(card, "Open an Existing Project", 320.0, false);
                    }
                    addLabel(contentType, "Version 27.3",
                             {0.0, 476.0, 720.0, 20.0},
                             11.0, 0.55, 0.58, 0.63, 2);
                }
            }
            status = ensureWindowPlatformSurface(window, true);
            if (!status) return status;
            MosaicAppKitWindowSemanticOrderFront(&window->windowSemantic);
            presenter.present(window->platformWindow);
        }
        handled = true;
        return core::Status::ok();
    }
    if (selector == "currentlyOpenWelcomeWindowController" ||
        selector == "currentlyOpenOrNewWelcomeWindowController") {
        if (lastWelcomeControllerToken != 0) {
            frame.generalPurpose[0] = lastWelcomeControllerToken;
            handled = true;
            return core::Status::ok();
        }
    }
    if (selector == "showFirstLaunchExperienceModallyIfNecessaryInWindow:" ||
        selector == "showWhatsNewWindowOnLaunchIfAppropriate" ||
        selector == "showWhatsNewInXcodeIfAppropriate") {
        frame.generalPurpose[0] = 0;
        handled = true;
        return core::Status::ok();
    }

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
        if (*kind == HostClassKind::Screen && selector == "screens") {
            frame.generalPurpose[0] = ensureTokenArray(
                state().screensArrayObject, {state().screenObject});
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Generic) {
            const auto matchesGeneric = [receiver](const char* name) {
                return classTokenMatchesGeneric(receiver, name);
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
            {
                std::string receiverClassName;
                if (objc::windowsRuntimeClassName(receiver, receiverClassName) &&
                    receiverClassName == "DVTOnboardingWindowManager" &&
                    selector == "createWindowWithInitialViewController:") {
                    uint64_t windowToken = 0;
                    HostObject* window = nullptr;
                    auto status = allocateObjectOfClass(
                        reinterpret_cast<uint64_t>(state().windowClass),
                        windowToken, window);
                    if (!status) return status;
                    const MosaicAppKitSemanticRect rect{0.0, 0.0, 720.0, 520.0};
                    MosaicAppKitWindowSemanticSetContentRect(
                        &window->windowSemantic, rect);
                    MosaicAppKitWindowSemanticSetStyleMask(
                        &window->windowSemantic, 15);
                    window->platformWindow =
                        presenter.createWindow(platformRect(rect));
                    if (window->platformWindow == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InternalError,
                            "Win32 could not create onboarding NSWindow host surface");
                    }
                    frame.generalPurpose[0] = windowToken;
                    handled = true;
                    return core::Status::ok();
                }
            }
            if (matchesGeneric("NSGraphicsContext")) {
                if (selector == "graphicsContextWithCGContext:flipped:" ||
                    selector == "graphicsContextWithBitmapImageRep:" ||
                    selector == "graphicsContextWithWindow:" ||
                    selector == "graphicsContextWithAttributes:") {
                    uint64_t token = 0;
                    HostObject* graphicsContext = nullptr;
                    auto status = allocateObjectOfClass(receiver, token, graphicsContext);
                    if (!status) return status;
                    SceneGraphicsContext handle =
                        selector == "graphicsContextWithCGContext:flipped:" &&
                                sceneGraphicsContextExists(frame.generalPurpose[2])
                            ? frame.generalPurpose[2]
                            : createSceneGraphicsContext();
                    graphicsContext->graphicsContextHandle = handle;
                    graphicsContext->graphicsContextFlipped =
                        selector == "graphicsContextWithCGContext:flipped:"
                            ? (frame.generalPurpose[3] != 0 ? 1 : 0)
                            : 1;
                    frame.generalPurpose[0] = token;
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "currentContext") {
                    frame.generalPurpose[0] = gCurrentNSGraphicsContextToken;
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "setCurrentContext:") {
                    gCurrentNSGraphicsContextToken = frame.generalPurpose[2];
                    SceneGraphicsContext sceneContext = 0;
                    if (auto* current =
                            objectForToken(gCurrentNSGraphicsContextToken);
                        current != nullptr) {
                        sceneContext = current->graphicsContextHandle;
                    }
                    setCurrentSceneGraphicsContext(sceneContext);
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "CGContext") {
                    auto* contextObject = objectForToken(receiver);
                    frame.generalPurpose[0] = contextObject != nullptr
                        ? contextObject->graphicsContextHandle : 0;
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "isFlipped") {
                    auto* contextObject = objectForToken(receiver);
                    frame.generalPurpose[0] = contextObject != nullptr
                        ? contextObject->graphicsContextFlipped : 1;
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "saveGraphicsState") {
                    if (auto* current =
                            objectForToken(gCurrentNSGraphicsContextToken);
                        current != nullptr && current->graphicsContextHandle != 0) {
                        saveSceneGraphicsState(current->graphicsContextHandle);
                    }
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "restoreGraphicsState") {
                    if (auto* current =
                            objectForToken(gCurrentNSGraphicsContextToken);
                        current != nullptr && current->graphicsContextHandle != 0) {
                        restoreSceneGraphicsState(current->graphicsContextHandle);
                    }
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "flushGraphics" ||
                    selector == "graphicsContextWithDeviceDescription:") {
                    handled = true;
                    return core::Status::ok();
                }
            }
            if (matchesGeneric("NSColor")) {
                bool colorFactory = false;
                double red = 0.0, green = 0.0, blue = 0.0, alpha = 1.0;
                if (selector == "blackColor") {
                    colorFactory = true;
                } else if (selector == "whiteColor") {
                    red = green = blue = 1.0; colorFactory = true;
                } else if (selector == "clearColor") {
                    alpha = 0.0; colorFactory = true;
                } else if (selector == "redColor") {
                    red = 1.0; green = blue = 0.0; colorFactory = true;
                } else if (selector == "greenColor") {
                    green = 1.0; colorFactory = true;
                } else if (selector == "blueColor") {
                    blue = 1.0; colorFactory = true;
                } else if (selector == "yellowColor") {
                    red = green = 1.0; colorFactory = true;
                } else if (selector == "cyanColor") {
                    green = blue = 1.0; colorFactory = true;
                } else if (selector == "magentaColor") {
                    red = blue = 1.0; colorFactory = true;
                } else if (selector == "orangeColor") {
                    red = 1.0; green = 0.5; colorFactory = true;
                } else if (selector == "purpleColor") {
                    red = 0.5; blue = 0.5; colorFactory = true;
                } else if (selector == "brownColor") {
                    red = 0.6; green = 0.4; blue = 0.2; colorFactory = true;
                } else if (selector == "grayColor") {
                    red = green = blue = 0.5; colorFactory = true;
                } else if (selector == "darkGrayColor") {
                    red = green = blue = 1.0 / 3.0; colorFactory = true;
                } else if (selector == "lightGrayColor") {
                    red = green = blue = 2.0 / 3.0; colorFactory = true;
                } else if (selector == "systemBlueColor" ||
                           selector == "controlAccentColor") {
                    red = 0.0; green = 0.478; blue = 1.0; colorFactory = true;
                } else if (selector == "systemRedColor") {
                    red = 1.0; green = 0.231; blue = 0.188; colorFactory = true;
                } else if (selector == "systemGreenColor") {
                    red = 0.204; green = 0.78; blue = 0.349; colorFactory = true;
                } else if (selector == "systemOrangeColor") {
                    red = 1.0; green = 0.584; blue = 0.0; colorFactory = true;
                } else if (selector == "systemYellowColor") {
                    red = 1.0; green = 0.8; blue = 0.0; colorFactory = true;
                } else if (selector == "systemGrayColor") {
                    red = green = blue = 0.557; colorFactory = true;
                } else if (selector == "systemPinkColor") {
                    red = 1.0; green = 0.176; blue = 0.333; colorFactory = true;
                } else if (selector == "systemPurpleColor") {
                    red = 0.686; green = 0.322; blue = 0.871; colorFactory = true;
                } else if (selector == "systemTealColor") {
                    red = 0.188; green = 0.690; blue = 0.780; colorFactory = true;
                } else if (selector == "systemIndigoColor") {
                    red = 0.345; green = 0.337; blue = 0.839; colorFactory = true;
                } else if (selector == "systemBrownColor") {
                    red = 0.635; green = 0.518; blue = 0.369; colorFactory = true;
                } else if (selector == "systemMintColor") {
                    red = 0.0; green = 0.780; blue = 0.745; colorFactory = true;
                } else if (selector == "systemCyanColor") {
                    red = 0.196; green = 0.678; blue = 0.902; colorFactory = true;
                } else if (selector == "labelColor" ||
                           selector == "textColor" ||
                           selector == "controlTextColor" ||
                           selector == "headerTextColor") {
                    colorFactory = true;
                } else if (selector == "secondaryLabelColor") {
                    red = green = blue = 0.235; alpha = 0.6; colorFactory = true;
                } else if (selector == "tertiaryLabelColor") {
                    red = green = blue = 0.235; alpha = 0.35; colorFactory = true;
                } else if (selector == "quaternaryLabelColor") {
                    red = green = blue = 0.235; alpha = 0.18; colorFactory = true;
                } else if (selector == "disabledControlTextColor") {
                    red = green = blue = 0.235; alpha = 0.35; colorFactory = true;
                } else if (selector == "placeholderTextColor") {
                    red = green = blue = 0.235; alpha = 0.35; colorFactory = true;
                } else if (selector == "linkColor") {
                    red = 0.0; green = 0.478; blue = 1.0; colorFactory = true;
                } else if (selector == "keyboardFocusIndicatorColor" ||
                           selector == "selectedControlColor" ||
                           selector == "highlightColor") {
                    red = 0.0; green = 0.478; blue = 1.0; colorFactory = true;
                } else if (selector == "selectedControlTextColor") {
                    red = green = blue = 1.0; colorFactory = true;
                } else if (selector == "controlColor") {
                    red = green = blue = 0.93; colorFactory = true;
                } else if (selector == "gridColor") {
                    red = green = blue = 0.5; alpha = 0.5; colorFactory = true;
                } else if (selector == "unemphasizedSelectedTextBackgroundColor") {
                    red = green = blue = 0.85; colorFactory = true;
                } else if (selector == "controlBackgroundColor" ||
                           selector == "textBackgroundColor" ||
                           selector == "windowBackgroundColor") {
                    red = green = blue = selector == "windowBackgroundColor"
                        ? 0.93 : 1.0;
                    colorFactory = true;
                } else if (selector == "selectedTextBackgroundColor") {
                    red = 0.71; green = 0.82; blue = 0.97; colorFactory = true;
                } else if (selector == "separatorColor") {
                    red = green = blue = 0.5; alpha = 0.4; colorFactory = true;
                } else if (selector == "colorWithWhite:alpha:" ||
                           selector == "colorWithCalibratedWhite:alpha:" ||
                           selector == "colorWithGenericGamma22White:alpha:") {
                    red = green = blue = vectorDouble(frame, 0);
                    alpha = vectorDouble(frame, 1);
                    colorFactory = true;
                } else if (selector == "colorWithRed:green:blue:alpha:" ||
                           selector == "colorWithCalibratedRed:green:blue:alpha:" ||
                           selector == "colorWithSRGBRed:green:blue:alpha:" ||
                           selector == "colorWithDeviceRed:green:blue:alpha:" ||
                           selector == "colorWithDisplayP3Red:green:blue:alpha:") {
                    red = vectorDouble(frame, 0);
                    green = vectorDouble(frame, 1);
                    blue = vectorDouble(frame, 2);
                    alpha = vectorDouble(frame, 3);
                    colorFactory = true;
                }
                if (colorFactory) {
                    uint64_t token = 0;
                    HostObject* color = nullptr;
                    auto status = allocateObjectOfClass(receiver, token, color);
                    if (!status) return status;
                    color->isColorObject = 1;
                    color->colorComponents[0] = red;
                    color->colorComponents[1] = green;
                    color->colorComponents[2] = blue;
                    color->colorComponents[3] = alpha;
                    frame.generalPurpose[0] = token;
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "colorNamed:bundle:" ||
                    selector == "colorNamed:" ||
                    selector == "dynamicallyResolvedColorWithName:resolver:" ||
                    selector == "colorWithName:dynamicProvider:") {
                    uint64_t token = 0;
                    HostObject* color = nullptr;
                    auto status = allocateObjectOfClass(receiver, token, color);
                    if (!status) return status;
                    color->isColorObject = 1;
                    color->colorComponents[0] = 0.0;
                    color->colorComponents[1] = 0.0;
                    color->colorComponents[2] = 0.0;
                    color->colorComponents[3] = 1.0;
                    frame.generalPurpose[0] = token;
                    handled = true;
                    return core::Status::ok();
                }
            }
            if (matchesGeneric("NSColorSpace")) {
                if (selector == "sRGBColorSpace" ||
                    selector == "deviceRGBColorSpace" ||
                    selector == "calibratedRGBColorSpace" ||
                    selector == "genericRGBColorSpace" ||
                    selector == "deviceGrayColorSpace" ||
                    selector == "calibratedWhiteColorSpace" ||
                    selector == "genericGrayColorSpace" ||
                    selector == "genericCMYKColorSpace" ||
                    selector == "displayP3ColorSpace" ||
                    selector == "extendedSRGBColorSpace") {
                    uint64_t token = 0;
                    HostObject* colorSpace = nullptr;
                    auto status = allocateObjectOfClass(receiver, token, colorSpace);
                    if (!status) return status;
                    frame.generalPurpose[0] = token;
                    handled = true;
                    return core::Status::ok();
                }
            }
            if (matchesGeneric("NSFont")) {
                bool fontFactory = false;
                double size = vectorDouble(frame, 0);
                uint64_t nameToken = 0;
                if (selector == "systemFontOfSize" ||
                    selector == "systemFontOfSize:" ||
                    selector == "boldSystemFontOfSize:" ||
                    selector == "labelFontOfSize:" ||
                    selector == "messageFontOfSize:" ||
                    selector == "controlContentFontOfSize:" ||
                    selector == "titleBarFontOfSize:" ||
                    selector == "menuFontOfSize:" ||
                    selector == "toolTipsFontOfSize:" ||
                    selector == "userFontOfSize:" ||
                    selector == "paletteFontOfSize:") {
                    fontFactory = true;
                } else if (selector == "systemFontOfSize:weight:" ||
                           selector == "monospacedSystemFontOfSize:weight:" ||
                           selector == "monospacedDigitSystemFontOfSize:weight:") {
                    fontFactory = true;
                } else if (selector == "fontWithName:size:") {
                    nameToken = frame.generalPurpose[2];
                    fontFactory = true;
                } else if (selector == "fontWithDescriptor:size:") {
                    nameToken = frame.generalPurpose[2];
                    fontFactory = true;
                }
                if (fontFactory) {
                    uint64_t token = 0;
                    HostObject* font = nullptr;
                    auto status = allocateObjectOfClass(receiver, token, font);
                    if (!status) return status;
                    font->fontSize = size;
                    font->fontNameObject = nameToken;
                    if (selector == "boldSystemFontOfSize:") {
                        font->fontWeight = 700;
                    } else if (selector == "systemFontOfSize:weight:" ||
                               selector == "monospacedSystemFontOfSize:weight:" ||
                               selector == "monospacedDigitSystemFontOfSize:weight:") {
                        const double weight = vectorDouble(frame, 0);
                        if (weight >= 0.55) {
                            font->fontWeight = 800;
                        } else if (weight >= 0.35) {
                            font->fontWeight = 700;
                        } else if (weight >= 0.25) {
                            font->fontWeight = 600;
                        } else if (weight >= 0.1) {
                            font->fontWeight = 500;
                        } else if (weight <= -0.5) {
                            font->fontWeight = 200;
                        } else if (weight <= -0.25) {
                            font->fontWeight = 300;
                        } else {
                            font->fontWeight = 400;
                        }
                    }
                    if (nameToken != 0) {
                        if (const auto name = guestConstantString(frame, nameToken);
                            name.has_value()) {
                            font->fontFamily = *name;
                        }
                    }
                    frame.generalPurpose[0] = token;
                    handled = true;
                    return core::Status::ok();
                }
            }
            if (matchesGeneric("NSImage")) {
                if (selector == "imageNamed:" ||
                    selector == "imageWithContentsOfFile:" ||
                    selector == "imageWithSystemSymbolName:accessibilityDescription:") {
                    uint64_t token = 0;
                    HostObject* image = nullptr;
                    auto status = allocateObjectOfClass(receiver, token, image);
                    if (!status) return status;
                    image->imageNameObject = frame.generalPurpose[2];
                    frame.generalPurpose[0] = token;
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "imageWithSize:flipped:drawingHandler:") {
                    uint64_t token = 0;
                    HostObject* image = nullptr;
                    auto status = allocateObjectOfClass(receiver, token, image);
                    if (!status) return status;
                    image->imageSize = {vectorDouble(frame, 0),
                                        vectorDouble(frame, 1)};
                    image->imageFlipped = frame.generalPurpose[2] != 0 ? 1 : 0;
                    frame.generalPurpose[0] = token;
                    handled = true;
                    return core::Status::ok();
                }
            }
            if (matchesGeneric("NSAttributedString") ||
                matchesGeneric("NSMutableAttributedString")) {
                if (selector == "attributedStringWithString:" ||
                    selector == "attributedStringWithString:attributes:" ||
                    selector == "attributedStringWithAttributedString:") {
                    uint64_t token = 0;
                    HostObject* attributed = nullptr;
                    auto status = allocateObjectOfClass(receiver, token, attributed);
                    if (!status) return status;
                    if (selector == "attributedStringWithAttributedString:") {
                        if (auto* other = objectForToken(frame.generalPurpose[2]);
                            other != nullptr) {
                            attributed->stringObject = other->stringObject;
                            attributed->stringLength = other->stringLength;
                        } else if (const auto text = guestConstantString(
                                       frame, frame.generalPurpose[2]);
                                   text.has_value()) {
                            attributed->stringObject = frame.generalPurpose[2];
                            attributed->stringLength = text->size();
                        }
                    } else {
                        attributed->stringObject = frame.generalPurpose[2];
                        if (const auto text = guestConstantString(
                                frame, frame.generalPurpose[2]);
                            text.has_value()) {
                            attributed->stringLength = text->size();
                        }
                    }
                    frame.generalPurpose[0] = token;
                    handled = true;
                    return core::Status::ok();
                }
            }
            if ((matchesGeneric("NSParagraphStyle") ||
                 matchesGeneric("NSMutableParagraphStyle")) &&
                selector == "defaultParagraphStyle") {
                uint64_t token = 0;
                HostObject* style = nullptr;
                auto status = allocateObjectOfClass(receiver, token, style);
                if (!status) return status;
                frame.generalPurpose[0] = token;
                handled = true;
                return core::Status::ok();
            }
            if (matchesGeneric("NSLayoutConstraint")) {
                if (selector ==
                    "constraintWithItem:attribute:relatedBy:toItem:attribute:multiplier:constant:") {
                    uint64_t token = 0;
                    HostObject* constraint = nullptr;
                    auto status =
                        allocateObjectOfClass(receiver, token, constraint);
                    if (!status) return status;
                    constraint->constraintMultiplier = vectorDouble(frame, 0);
                    constraint->constraintConstant = vectorDouble(frame, 1);
                    frame.generalPurpose[0] = token;
                    handled = true;
                    return core::Status::ok();
                }
                if (selector == "activateConstraints:" ||
                    selector == "deactivateConstraints:") {
                    handled = true;
                    return core::Status::ok();
                }
            }
            if (matchesGeneric("NSMenuItem") && selector == "separatorItem") {
                uint64_t token = 0;
                HostObject* item = nullptr;
                auto status = allocateObjectOfClass(receiver, token, item);
                if (!status) return status;
                item->menuItemEnabled = 0;
                item->menuItemSeparator = 1;
                frame.generalPurpose[0] = token;
                handled = true;
                return core::Status::ok();
            }
            if (matchesGeneric("NSMenuItem") &&
                selector == "sectionHeaderWithTitle:") {
                uint64_t token = 0;
                HostObject* item = nullptr;
                auto status = allocateObjectOfClass(receiver, token, item);
                if (!status) return status;
                item->titleObject = frame.generalPurpose[2];
                item->menuItemEnabled = 0;
                item->menuItemSectionHeader = 1;
                frame.generalPurpose[0] = token;
                handled = true;
                return core::Status::ok();
            }
            if (matchesGeneric("NSMenu") &&
                selector == "popUpContextMenu:withEvent:forView:") {
                frame.generalPurpose[0] = 0;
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
            bindPlatformSemantic(objectToken, object);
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
            object->titleObject = frame.generalPurpose[2];
            object->targetObject = frame.generalPurpose[3];
            object->actionObject = frame.generalPurpose[4];
            bindPlatformSemantic(objectToken, object);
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
            if (selector == "addLocalMonitorForEventsMatchingMask:handler:" ||
                selector == "addGlobalMonitorForEventsMatchingMask:handler:") {
                // The Win32 host event loop pumps its own messages and does
                // not feed guest NSEvent streams yet. Return an opaque,
                // retainable monitor token so clients can install and remove
                // monitors without assuming nil means failure.
                uint64_t monitorToken = 0;
                HostObject* monitor = nullptr;
                auto status = allocateObjectOfClass(
                    reinterpret_cast<uint64_t>(state().objectClass),
                    monitorToken, monitor);
                if (!status) return status;
                frame.generalPurpose[0] = monitorToken;
                handled = true;
                return core::Status::ok();
            }
            if (selector == "removeMonitor:") {
                frame.generalPurpose[0] = 0;
                handled = true;
                return core::Status::ok();
            }
        }
        if (*kind == HostClassKind::Window &&
            selector == "windowNumbersWithOptions:") {
            uint64_t cache = 0;
            frame.generalPurpose[0] = ensureTokenArray(cache, {});
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Window &&
            selector == "windowWithWindowNumber:") {
            frame.generalPurpose[0] = 0;
            handled = true;
            return core::Status::ok();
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
            bindPlatformSemantic(button, hostButton);
            presenter.setViewFrame(hostButton->platformView, {0.0, 0.0, 14.0, 14.0});
            frame.generalPurpose[0] = button;
            handled = true;
            return core::Status::ok();
        }
        if (*kind == HostClassKind::Window &&
            (selector == "openPanel" || selector == "savePanel")) {
            uint64_t panel = 0;
            if (!allocateWin32AppKitObject(receiver, panel))
                return core::Status::error(core::StatusCode::InternalError,
                                           "could not allocate NSOpenPanel/NSSavePanel");
            frame.generalPurpose[0] = panel;
            handled = true;
            return core::Status::ok();
        }
        return core::Status::ok();
    }

    HostObject* object = objectForToken(receiver);
    if (object == nullptr) return core::Status::ok();
    handled = true;
    if (object->kind == HostClassKind::Generic &&
        receiverClassNamed(receiver, "NSGraphicsContext")) {
        if (selector == "CGContext") {
            frame.generalPurpose[0] = object->graphicsContextHandle;
            return core::Status::ok();
        }
        if (selector == "isFlipped") {
            frame.generalPurpose[0] = object->graphicsContextFlipped;
            return core::Status::ok();
        }
        if (selector == "saveGraphicsState") {
            if (object->graphicsContextHandle != 0) {
                saveSceneGraphicsState(object->graphicsContextHandle);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "restoreGraphicsState") {
            if (object->graphicsContextHandle != 0) {
                restoreSceneGraphicsState(object->graphicsContextHandle);
            }
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "flushGraphics" || selector == "flush") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
    }
    if (selector == "setAccessibilityIdentifier:" ||
        selector == "setAccessibilityLabel:" ||
        selector == "updateConstraintsIfNeeded" ||
        selector == "layoutIfNeeded" ||
        selector == "layoutSubtreeIfNeeded") {
        frame.generalPurpose[0] = 0;
        return core::Status::ok();
    }
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (object->isCollectionArray) {
        if (selector == "count") {
            frame.generalPurpose[0] = object->arrayElements.size();
            return core::Status::ok();
        }
        if (selector == "countByEnumeratingWithState:objects:count:") {
            const uint64_t stateAddress = frame.generalPurpose[2];
            const uint64_t objectsAddress = frame.generalPurpose[3];
            const uint64_t capacity = frame.generalPurpose[4];
            std::array<uint8_t, 64> state{};
            if (!readGuestBytes(frame, stateAddress, state.data(), state.size())) {
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "NSFastEnumerationState is not readable");
            }
            uint64_t index = 0;
            std::memcpy(&index, state.data(), sizeof(index));
            const uint64_t remaining =
                index < object->arrayElements.size()
                    ? object->arrayElements.size() - index : 0;
            const uint64_t count = (std::min)(remaining, capacity);
            if (count != 0 &&
                !writeGuestBytes(frame, objectsAddress,
                                 object->arrayElements.data() + index,
                                 static_cast<size_t>(count) * sizeof(uint64_t))) {
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "NSFastEnumeration objects buffer is not writable");
            }
            index += count;
            const uint64_t itemsPointer = count == 0 ? 0 : objectsAddress;
            const uint64_t mutationsPointer = stateAddress + 24;
            std::memcpy(state.data(), &index, sizeof(index));
            std::memcpy(state.data() + 8, &itemsPointer, sizeof(itemsPointer));
            std::memcpy(state.data() + 16, &mutationsPointer,
                        sizeof(mutationsPointer));
            if (!writeGuestBytes(frame, stateAddress, state.data(),
                                 state.size())) {
                return core::Status::error(
                    core::StatusCode::InvalidFormat,
                    "NSFastEnumerationState is not writable");
            }
            frame.generalPurpose[0] = count;
            return core::Status::ok();
        }
        if (selector == "objectAtIndex:" ||
            selector == "objectAtIndexedSubscript:") {
            const size_t index = static_cast<size_t>(frame.generalPurpose[2]);
            frame.generalPurpose[0] = index < object->arrayElements.size()
                ? object->arrayElements[index] : 0;
            return core::Status::ok();
        }
        if (selector == "firstObject") {
            frame.generalPurpose[0] = object->arrayElements.empty()
                ? 0 : object->arrayElements.front();
            return core::Status::ok();
        }
        if (selector == "lastObject") {
            frame.generalPurpose[0] = object->arrayElements.empty()
                ? 0 : object->arrayElements.back();
            return core::Status::ok();
        }
        if (selector == "getObjects:range:") {
            const uint64_t destination = frame.generalPurpose[2];
            const size_t location = static_cast<size_t>(frame.generalPurpose[3]);
            const size_t count = static_cast<size_t>(frame.generalPurpose[4]);
            if (destination != 0 && count != 0 &&
                location <= object->arrayElements.size() &&
                count <= object->arrayElements.size() - location) {
                if (!writeGuestBytes(frame, destination,
                                     object->arrayElements.data() + location,
                                     count * sizeof(uint64_t))) {
                    return core::Status::error(
                        core::StatusCode::InvalidFormat,
                        "NSArray getObjects:range: destination is not writable");
                }
            }
            return core::Status::ok();
        }
    }
    if (object->isColorObject) {
        auto allocateDerivedColor = [&](const double components[4],
                                        uint64_t& token) -> core::Status {
            uint64_t colorClass = 0;
            if (!objc::windowsHostObjectClass(receiver, colorClass)) {
                return core::Status::error(
                    core::StatusCode::InternalError,
                    "NSColor host object has no class token");
            }
            HostObject* created = nullptr;
            auto status = allocateObjectOfClass(colorClass, token, created);
            if (!status) return status;
            created->isColorObject = 1;
            for (size_t index = 0; index < 4; ++index) {
                created->colorComponents[index] = components[index];
            }
            return core::Status::ok();
        };
        if (selector == "colorUsingColorSpace:") {
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "CGColor") {
            if (object->cgColorHandle == 0) {
                object->cgColorHandle = createSceneGraphicsColor(
                    object->colorComponents[0], object->colorComponents[1],
                    object->colorComponents[2], object->colorComponents[3]);
            }
            frame.generalPurpose[0] = object->cgColorHandle;
            return core::Status::ok();
        }
        if (selector == "colorWithAlphaComponent:") {
            const double components[4] = {
                object->colorComponents[0], object->colorComponents[1],
                object->colorComponents[2], vectorDouble(frame, 0)};
            uint64_t token = 0;
            auto status = allocateDerivedColor(components, token);
            if (!status) return status;
            frame.generalPurpose[0] = token;
            return core::Status::ok();
        }
        if (selector == "blendedColorWithFraction:ofColor:") {
            double fraction = vectorDouble(frame, 0);
            if (fraction < 0.0) fraction = 0.0;
            if (fraction > 1.0) fraction = 1.0;
            const double otherComponents[4] = {0.0, 0.0, 0.0, 1.0};
            const double* other = otherComponents;
            double otherStorage[4] = {0.0, 0.0, 0.0, 1.0};
            if (auto* otherObject = objectForToken(frame.generalPurpose[2]);
                otherObject != nullptr && otherObject->isColorObject) {
                for (size_t index = 0; index < 4; ++index) {
                    otherStorage[index] = otherObject->colorComponents[index];
                }
                other = otherStorage;
            }
            double components[4]{};
            for (size_t index = 0; index < 4; ++index) {
                components[index] = object->colorComponents[index] * (1.0 - fraction) +
                                    other[index] * fraction;
            }
            uint64_t token = 0;
            auto status = allocateDerivedColor(components, token);
            if (!status) return status;
            frame.generalPurpose[0] = token;
            return core::Status::ok();
        }
        if (selector == "alphaComponent") {
            setVectorDouble(frame, 0, object->colorComponents[3]);
            return core::Status::ok();
        }
        if (selector == "redComponent") {
            setVectorDouble(frame, 0, object->colorComponents[0]);
            return core::Status::ok();
        }
        if (selector == "greenComponent") {
            setVectorDouble(frame, 0, object->colorComponents[1]);
            return core::Status::ok();
        }
        if (selector == "blueComponent") {
            setVectorDouble(frame, 0, object->colorComponents[2]);
            return core::Status::ok();
        }
        if (selector == "whiteComponent") {
            setVectorDouble(frame, 0,
                            (object->colorComponents[0] +
                             object->colorComponents[1] +
                             object->colorComponents[2]) / 3.0);
            return core::Status::ok();
        }
        if (selector == "numberOfComponents") {
            frame.generalPurpose[0] = 4;
            return core::Status::ok();
        }
        if (selector == "getRed:green:blue:alpha:") {
            double values[4] = {object->colorComponents[0],
                                object->colorComponents[1],
                                object->colorComponents[2],
                                object->colorComponents[3]};
            const uint64_t pointers[4] = {frame.generalPurpose[2],
                                          frame.generalPurpose[3],
                                          frame.generalPurpose[4],
                                          frame.generalPurpose[5]};
            for (size_t index = 0; index < 4; ++index) {
                if (pointers[index] != 0 &&
                    !writeGuestBytes(frame, pointers[index], &values[index],
                                     sizeof(double))) {
                    frame.generalPurpose[0] = 0;
                    return core::Status::ok();
                }
            }
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "getWhite:alpha:") {
            double white = (object->colorComponents[0] +
                            object->colorComponents[1] +
                            object->colorComponents[2]) / 3.0;
            double alpha = object->colorComponents[3];
            if (frame.generalPurpose[2] != 0 &&
                !writeGuestBytes(frame, frame.generalPurpose[2], &white,
                                 sizeof(double))) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (frame.generalPurpose[3] != 0 &&
                !writeGuestBytes(frame, frame.generalPurpose[3], &alpha,
                                 sizeof(double))) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            frame.generalPurpose[0] = 1;
            return core::Status::ok();
        }
        if (selector == "colorSpace") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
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
            object->applicationRunning = 1;
            object->applicationActive = 1;
            // NSApplicationMain's Win32 entry point owns the real event loop.
            // A guest-initiated -[NSApplication run] must not block host
            // dispatch; expose already-ordered windows and return.
            for (const uint64_t windowToken : object->applicationWindows) {
                if (auto* window = objectForToken(windowToken);
                    window != nullptr && window->kind == HostClassKind::Window &&
                    MosaicAppKitWindowSemanticIsVisible(
                        &window->windowSemantic)) {
                    const auto status = ensureWindowPlatformSurface(window, true);
                    if (!status) return status;
                    if (window->platformWindow != nullptr) {
                        presenter.present(window->platformWindow);
                    }
                }
            }
            frame.generalPurpose[0] = 0;
        } else if (selector == "finishLaunching") {
            handled = true;
            object->applicationRunning = 1;
            object->applicationActive = 1;
        } else if (selector == "stopModal" || selector == "stopModalWithCode:" ||
                   selector == "abortModal" || selector == "terminate:" ||
                   selector == "stop:" || selector == "hide:" ||
                   selector == "unhide:" || selector == "activate" ||
                   selector == "deactivate") {
            handled = true;
            if (selector == "activate") object->applicationActive = 1;
            if (selector == "deactivate") object->applicationActive = 0;
        } else if (selector == "activateIgnoringOtherApps:") {
            handled = true;
            object->applicationActive = 1;
        } else if (selector == "runModalForWindow:") {
            handled = true;
            if (auto* window = objectForToken(frame.generalPurpose[2]);
                window != nullptr && window->kind == HostClassKind::Window) {
                const auto status = ensureWindowPlatformSurface(window, true);
                if (!status) return status;
                MosaicAppKitWindowSemanticOrderFront(&window->windowSemantic);
                if (window->platformWindow != nullptr) {
                    presenter.present(window->platformWindow);
                }
                noteWindowOrderFront(frame.generalPurpose[2]);
            }
            frame.generalPurpose[0] = 1;
        } else if (selector == "setDelegate:") {
            handled = true;
            object->delegateObject = frame.generalPurpose[2];
        } else if (selector == "delegate") {
            handled = true;
            frame.generalPurpose[0] = object->delegateObject;
        } else if (selector == "setActivationPolicy:") {
            handled = true;
            object->activationPolicy = frame.generalPurpose[2];
            frame.generalPurpose[0] = 1;
        } else if (selector == "activationPolicy") {
            handled = true;
            frame.generalPurpose[0] = object->activationPolicy;
        } else if (selector == "isActive") {
            handled = true;
            frame.generalPurpose[0] = object->applicationActive;
        } else if (selector == "isRunning") {
            handled = true;
            frame.generalPurpose[0] = object->applicationRunning;
        } else if (selector == "windows") {
            handled = true;
            frame.generalPurpose[0] = ensureTokenArray(
                object->windowsArrayObject, object->applicationWindows);
        } else if (selector == "mainWindow") {
            handled = true;
            frame.generalPurpose[0] = object->mainWindowObject;
        } else if (selector == "keyWindow") {
            handled = true;
            frame.generalPurpose[0] = object->keyWindowObject;
        } else if (selector == "setMainWindow:") {
            handled = true;
            object->mainWindowObject = frame.generalPurpose[2];
        } else if (selector == "setKeyWindow:") {
            handled = true;
            object->keyWindowObject = frame.generalPurpose[2];
        } else if (selector == "appearance" ||
                   selector == "effectiveAppearance" ||
                   selector == "nextEventMatchingMask:untilDate:inMode:dequeue:") {
            handled = true;
            frame.generalPurpose[0] = 0;
        } else if (selector == "mainMenu") {
            handled = true;
            frame.generalPurpose[0] = object->mainMenuObject;
        } else if (selector == "setMainMenu:") {
            handled = true;
            object->mainMenuObject = frame.generalPurpose[2];
        } else if (selector == "servicesMenu") {
            handled = true;
            frame.generalPurpose[0] = object->servicesMenuObject;
        } else if (selector == "setServicesMenu:") {
            handled = true;
            object->servicesMenuObject = frame.generalPurpose[2];
        } else if (selector == "windowsMenu") {
            handled = true;
            frame.generalPurpose[0] = object->windowsMenuObject;
        } else if (selector == "setWindowsMenu:") {
            handled = true;
            object->windowsMenuObject = frame.generalPurpose[2];
        } else if (selector == "helpMenu") {
            handled = true;
            frame.generalPurpose[0] = object->helpMenuObject;
        } else if (selector == "setHelpMenu:") {
            handled = true;
            object->helpMenuObject = frame.generalPurpose[2];
        } else if (selector == "applicationIconImage") {
            handled = true;
            frame.generalPurpose[0] = object->applicationIconImageObject;
        } else if (selector == "setApplicationIconImage:") {
            handled = true;
            object->applicationIconImageObject = frame.generalPurpose[2];
        } else if (selector == "dockTile") {
            handled = true;
            frame.generalPurpose[0] = object->dockTileObject;
        } else if (selector == "setDockTile:") {
            handled = true;
            object->dockTileObject = frame.generalPurpose[2];
        } else if (selector == "targetForAction:to:from:" ||
                   selector == "targetForAction:" ||
                   selector == "sendAction:to:from:") {
            handled = true;
            frame.generalPurpose[0] = 0;
        } else {
            handled = false;
        }
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::Screen &&
        (selector == "frame" || selector == "visibleFrame")) {
        const int width = GetSystemMetrics(SM_CXSCREEN);
        const int height = GetSystemMetrics(SM_CYSCREEN);
        setVectorRect(frame, {0.0, 0.0,
                              width > 0 ? static_cast<double>(width) : 1280.0,
                              height > 0 ? static_cast<double>(height) : 800.0});
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::Screen &&
        selector == "backingScaleFactor") {
        setVectorDouble(frame, 0, 1.0);
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::View ||
        object->kind == HostClassKind::TextField ||
        object->kind == HostClassKind::Button) {
        auto& semantic = object->viewSemantic;
        if (selector == "initWithRootView:") {
            object->rootViewObject = frame.generalPurpose[2];
            object->platformView = presenter.createView(platformRect(
                MosaicAppKitViewSemanticFrame(&semantic)));
            bindPlatformSemantic(receiver, object);
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "rootView") {
            frame.generalPurpose[0] = object->rootViewObject;
            return core::Status::ok();
        }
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
            bindPlatformSemantic(receiver, object);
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
        if (selector == "setAutoresizingMask:") {
            semantic.autoresizingMask = frame.generalPurpose[2];
            return core::Status::ok();
        }
        if (selector == "autoresizingMask") {
            frame.generalPurpose[0] = semantic.autoresizingMask;
            return core::Status::ok();
        }
        if (selector == "setTranslatesAutoresizingMaskIntoConstraints:") {
            object->translatesAutoresizingMaskIntoConstraints =
                frame.generalPurpose[2] != 0 ? 1 : 0;
            return core::Status::ok();
        }
        if (selector == "translatesAutoresizingMaskIntoConstraints") {
            frame.generalPurpose[0] = object->translatesAutoresizingMaskIntoConstraints;
            return core::Status::ok();
        }
        if (selector == "removeFromSuperview") {
            MosaicAppKitViewSemanticSetSuperview(&semantic, 0);
            MosaicAppKitViewSemanticSetWindow(&semantic, 0);
            presenter.removeFromSuperview(object->platformView);
            return core::Status::ok();
        }
        if (selector == "subviews") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "setAlphaValue:") {
            const double value = vectorDouble(frame, 0);
            object->viewAlphaValue = value;
            presenter.setViewAlpha(object->platformView, value);
            return core::Status::ok();
        }
        if (selector == "alphaValue") {
            setVectorDouble(frame, 0, object->viewAlphaValue);
            return core::Status::ok();
        }
        if (selector == "setBackgroundColor:") {
            object->backgroundColorObject = frame.generalPurpose[2];
            return core::Status::ok();
        }
        if (selector == "backgroundColor") {
            frame.generalPurpose[0] = object->backgroundColorObject;
            return core::Status::ok();
        }
        if (selector == "setDrawsBackground:") {
            object->drawsBackground = frame.generalPurpose[2] != 0 ? 1 : 0;
            return core::Status::ok();
        }
        if (selector == "drawsBackground") {
            frame.generalPurpose[0] = object->drawsBackground;
            return core::Status::ok();
        }
        if (selector == "intrinsicContentSize" || selector == "fittingSize") {
            setVectorSize(frame, {0.0, 0.0});
            return core::Status::ok();
        }
        if (selector == "layout" || selector == "layoutSubtreeIfNeeded" ||
            selector == "invalidateIntrinsicContentSize" ||
            selector == "setNeedsLayout") {
            return core::Status::ok();
        }
        if (selector == "hitTest:") {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        if (selector == "acceptsFirstResponder") {
            frame.generalPurpose[0] =
                (object->kind == HostClassKind::TextField ||
                 object->kind == HostClassKind::Button)
                    ? 1
                    : 0;
            return core::Status::ok();
        }
        if (selector == "setNeedsDisplay:" || selector == "setNeedsDisplayInRect:") {
            object->needsDisplay = 1;
            return renderViewIntoScene(receiver, object, false);
        }
        if (selector == "displayIfNeeded" || selector == "display") {
            return renderViewIntoScene(receiver, object, selector == "display");
        }
        if (selector == "addTrackingArea:" || selector == "removeTrackingArea:") {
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
        if (object->kind == HostClassKind::Button) {
            if (selector == "setTitle:" || selector == "setAttributedTitle:") {
                object->titleObject = frame.generalPurpose[2];
                const auto text = guestConstantString(frame, frame.generalPurpose[2]);
                if (text.has_value()) presenter.setTitleUTF8(object->platformView, *text);
                return core::Status::ok();
            }
            if (selector == "title" || selector == "attributedTitle") {
                frame.generalPurpose[0] = object->titleObject;
                return core::Status::ok();
            }
            if (selector == "setTarget:") {
                object->targetObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "target") {
                frame.generalPurpose[0] = object->targetObject;
                return core::Status::ok();
            }
            if (selector == "setAction:") {
                object->actionObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "action") {
                frame.generalPurpose[0] = object->actionObject;
                return core::Status::ok();
            }
            if (selector == "setEnabled:") {
                object->enabled = frame.generalPurpose[2] != 0 ? 1 : 0;
                return core::Status::ok();
            }
            if (selector == "isEnabled") {
                frame.generalPurpose[0] = object->enabled;
                return core::Status::ok();
            }
            if (selector == "setState:") {
                object->controlState = static_cast<int64_t>(frame.generalPurpose[2]);
                return core::Status::ok();
            }
            if (selector == "state") {
                frame.generalPurpose[0] = static_cast<uint64_t>(object->controlState);
                return core::Status::ok();
            }
            if (selector == "setButtonType:") {
                object->buttonType = static_cast<int64_t>(frame.generalPurpose[2]);
                return core::Status::ok();
            }
            if (selector == "buttonType") {
                frame.generalPurpose[0] = static_cast<uint64_t>(object->buttonType);
                return core::Status::ok();
            }
            if (selector == "setBezelStyle:") {
                object->bezelStyle = static_cast<int64_t>(frame.generalPurpose[2]);
                return core::Status::ok();
            }
            if (selector == "bezelStyle") {
                frame.generalPurpose[0] = static_cast<uint64_t>(object->bezelStyle);
                return core::Status::ok();
            }
            if (selector == "setKeyEquivalent:") {
                object->keyEquivalentObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "keyEquivalent") {
                frame.generalPurpose[0] = object->keyEquivalentObject;
                return core::Status::ok();
            }
            if (selector == "setImage:") {
                object->imageObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "image") {
                frame.generalPurpose[0] = object->imageObject;
                return core::Status::ok();
            }
            if (selector == "setImagePosition:") {
                object->imagePosition = static_cast<int64_t>(frame.generalPurpose[2]);
                return core::Status::ok();
            }
            if (selector == "imagePosition") {
                frame.generalPurpose[0] = static_cast<uint64_t>(object->imagePosition);
                return core::Status::ok();
            }
            if (selector == "setAlignment:") {
                presenter.setLabelAlignment(object->platformView, frame.generalPurpose[2]);
                return core::Status::ok();
            }
            if (selector == "performClick:" || selector == "performClick") {
                if (object->enabled != 0) {
                    auto status = invokeWin32AppKitAction(
                        object->targetObject, object->actionObject, receiver);
                    if (!status) return status;
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
        }
        handled = false;
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::Generic) {
        if (receiverClassNamed(receiver, "NSMenu")) {
            if (selector == "init" || selector == "initWithCoder:") {
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "initWithTitle:") {
                object->titleObject = frame.generalPurpose[2];
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "title") {
                frame.generalPurpose[0] = object->titleObject;
                return core::Status::ok();
            }
            if (selector == "setTitle:") {
                object->titleObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "delegate") {
                frame.generalPurpose[0] = object->delegateObject;
                return core::Status::ok();
            }
            if (selector == "setDelegate:") {
                object->delegateObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "identifier" || selector == "accessibilityIdentifier") {
                frame.generalPurpose[0] = object->identifierObject;
                return core::Status::ok();
            }
            if (selector == "setIdentifier:") {
                object->identifierObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "autoenablesItems") {
                frame.generalPurpose[0] = object->menuAutoenablesItems;
                return core::Status::ok();
            }
            if (selector == "setAutoenablesItems:") {
                object->menuAutoenablesItems =
                    frame.generalPurpose[2] != 0 ? 1 : 0;
                return core::Status::ok();
            }
            if (selector == "showsStateColumn") {
                frame.generalPurpose[0] = object->menuShowsStateColumn;
                return core::Status::ok();
            }
            if (selector == "setShowsStateColumn:") {
                object->menuShowsStateColumn =
                    frame.generalPurpose[2] != 0 ? 1 : 0;
                return core::Status::ok();
            }
            if (selector == "minimumWidth") {
                setVectorDouble(frame, 0, object->menuMinimumWidth);
                return core::Status::ok();
            }
            if (selector == "setMinimumWidth:") {
                object->menuMinimumWidth = vectorDouble(frame, 0);
                return core::Status::ok();
            }
            if (selector == "size" || selector == "menuSize") {
                setVectorSize(frame, {object->menuMinimumWidth, 0.0});
                return core::Status::ok();
            }
            if (selector == "numberOfItems") {
                frame.generalPurpose[0] = object->menuItemTokens.size();
                return core::Status::ok();
            }
            if (selector == "itemArray") {
                frame.generalPurpose[0] = ensureTokenArray(
                    object->menuItemsArrayObject, object->menuItemTokens);
                return core::Status::ok();
            }
            if (selector == "itemAtIndex:") {
                const size_t index = static_cast<size_t>(
                    frame.generalPurpose[2]);
                frame.generalPurpose[0] =
                    index < object->menuItemTokens.size()
                        ? object->menuItemTokens[index] : 0;
                return core::Status::ok();
            }
            if (selector == "setItemArray:") {
                object->menuItemTokens.clear();
                std::vector<uint64_t> items;
                {
                    std::lock_guard lock(state().mutex);
                    if (const auto found = state().objects.find(
                            frame.generalPurpose[2]);
                        found != state().objects.end() &&
                        found->second != nullptr) {
                        items = found->second->arrayElements;
                    }
                }
                object->menuItemTokens = std::move(items);
                object->menuItemsArrayObject = 0;
                return core::Status::ok();
            }
            if (selector == "indexOfItemWithTag:") {
                const int64_t tag = static_cast<int64_t>(
                    frame.generalPurpose[2]);
                int64_t match = -1;
                for (size_t i = 0; i < object->menuItemTokens.size(); ++i) {
                    auto* item = objectForToken(object->menuItemTokens[i]);
                    if (item != nullptr && item->menuItemTag == tag) {
                        match = static_cast<int64_t>(i);
                        break;
                    }
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(match);
                return core::Status::ok();
            }
            if (selector == "indexOfItem:") {
                const uint64_t wanted = frame.generalPurpose[2];
                int64_t match = -1;
                for (size_t i = 0; i < object->menuItemTokens.size(); ++i) {
                    if (object->menuItemTokens[i] == wanted) {
                        match = static_cast<int64_t>(i);
                        break;
                    }
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(match);
                return core::Status::ok();
            }
            if (selector == "indexOfItemWithRepresentedObject:") {
                const uint64_t wanted = frame.generalPurpose[2];
                int64_t match = -1;
                for (size_t i = 0; i < object->menuItemTokens.size(); ++i) {
                    auto* item = objectForToken(object->menuItemTokens[i]);
                    if (item != nullptr &&
                        item->representedObject == wanted) {
                        match = static_cast<int64_t>(i);
                        break;
                    }
                }
                frame.generalPurpose[0] = static_cast<uint64_t>(match);
                return core::Status::ok();
            }
            if (selector == "itemWithTag:") {
                const int64_t tag = static_cast<int64_t>(
                    frame.generalPurpose[2]);
                uint64_t match = 0;
                for (const uint64_t itemToken : object->menuItemTokens) {
                    auto* item = objectForToken(itemToken);
                    if (item != nullptr && item->menuItemTag == tag) {
                        match = itemToken;
                        break;
                    }
                }
                frame.generalPurpose[0] = match;
                return core::Status::ok();
            }
            if (selector == "itemWithTitle:") {
                const auto wanted = guestConstantString(
                    frame, frame.generalPurpose[2]);
                uint64_t match = 0;
                if (wanted.has_value()) {
                    for (const uint64_t itemToken : object->menuItemTokens) {
                        auto* item = objectForToken(itemToken);
                        if (item == nullptr) continue;
                        const auto title = guestConstantString(
                            frame, item->titleObject);
                        if (title.has_value() && *title == *wanted) {
                            match = itemToken;
                            break;
                        }
                    }
                }
                frame.generalPurpose[0] = match;
                return core::Status::ok();
            }
            const auto allocateMenuItem = [&]() -> uint64_t {
                const auto found = state().genericClasses.find("NSMenuItem");
                if (found == state().genericClasses.end() ||
                    found->second == nullptr) {
                    return 0;
                }
                uint64_t token = 0;
                HostObject* item = nullptr;
                if (!allocateObjectOfClass(
                        reinterpret_cast<uint64_t>(found->second), token,
                        item)) {
                    return 0;
                }
                item->menuObject = receiver;
                return token;
            };
            if (selector == "addItemWithTitle:action:keyEquivalent:") {
                const uint64_t itemToken = allocateMenuItem();
                auto* item = objectForToken(itemToken);
                if (item != nullptr) {
                    item->titleObject = frame.generalPurpose[2];
                    item->actionObject = frame.generalPurpose[3];
                    item->keyEquivalentObject = frame.generalPurpose[4];
                    object->menuItemTokens.push_back(itemToken);
                    object->menuItemsArrayObject = 0;
                }
                frame.generalPurpose[0] = itemToken;
                return core::Status::ok();
            }
            if (selector == "insertItemWithTitle:action:keyEquivalent:atIndex:") {
                const uint64_t itemToken = allocateMenuItem();
                auto* item = objectForToken(itemToken);
                if (item != nullptr) {
                    item->titleObject = frame.generalPurpose[2];
                    item->actionObject = frame.generalPurpose[3];
                    item->keyEquivalentObject = frame.generalPurpose[4];
                    const size_t index = std::min<size_t>(
                        static_cast<size_t>(frame.generalPurpose[5]),
                        object->menuItemTokens.size());
                    object->menuItemTokens.insert(
                        object->menuItemTokens.begin() +
                            static_cast<ptrdiff_t>(index),
                        itemToken);
                    object->menuItemsArrayObject = 0;
                }
                frame.generalPurpose[0] = itemToken;
                return core::Status::ok();
            }
            if (selector == "addItem:" || selector == "insertItem:atIndex:") {
                const uint64_t itemToken = frame.generalPurpose[2];
                if (auto* item = objectForToken(itemToken);
                    item != nullptr) {
                    item->menuObject = receiver;
                }
                if (selector == "addItem:") {
                    object->menuItemTokens.push_back(itemToken);
                } else {
                    const size_t index = std::min<size_t>(
                        static_cast<size_t>(frame.generalPurpose[3]),
                        object->menuItemTokens.size());
                    object->menuItemTokens.insert(
                        object->menuItemTokens.begin() +
                            static_cast<ptrdiff_t>(index),
                        itemToken);
                }
                object->menuItemsArrayObject = 0;
                return core::Status::ok();
            }
            if (selector == "removeAllItems") {
                object->menuItemTokens.clear();
                object->menuItemsArrayObject = 0;
                return core::Status::ok();
            }
            if (selector == "removeItemAtIndex:") {
                const size_t index = static_cast<size_t>(
                    frame.generalPurpose[2]);
                if (index < object->menuItemTokens.size()) {
                    object->menuItemTokens.erase(
                        object->menuItemTokens.begin() +
                        static_cast<ptrdiff_t>(index));
                    object->menuItemsArrayObject = 0;
                }
                return core::Status::ok();
            }
            if (selector == "removeItem:") {
                const uint64_t itemToken = frame.generalPurpose[2];
                object->menuItemTokens.erase(
                    std::remove(object->menuItemTokens.begin(),
                                object->menuItemTokens.end(), itemToken),
                    object->menuItemTokens.end());
                object->menuItemsArrayObject = 0;
                return core::Status::ok();
            }
            if (selector == "setSubmenu:forItem:") {
                if (auto* item = objectForToken(frame.generalPurpose[3]);
                    item != nullptr) {
                    item->submenuObject = frame.generalPurpose[2];
                    if (auto* submenu = objectForToken(
                            frame.generalPurpose[2]);
                        submenu != nullptr) {
                        submenu->menuObject = receiver;
                    }
                }
                return core::Status::ok();
            }
            if (selector == "performKeyEquivalent:" ||
                selector == "update" || selector == "cancelTracking" ||
                selector == "setMenuRepresentation:" ||
                selector == "setSupermenu:" || selector == "setFont:") {
                return core::Status::ok();
            }
            if (selector == "popUpMenuPositioningItem:atLocation:inView:") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
        }
        if (receiverClassNamed(receiver, "NSMenuItem")) {
            if (selector == "init" || selector == "initWithCoder:" ||
                selector == "initWithTitle:action:keyEquivalent:") {
                if (selector == "initWithTitle:action:keyEquivalent:") {
                    object->titleObject = frame.generalPurpose[2];
                    object->actionObject = frame.generalPurpose[3];
                    object->keyEquivalentObject = frame.generalPurpose[4];
                }
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "title") {
                frame.generalPurpose[0] = object->titleObject;
                return core::Status::ok();
            }
            if (selector == "setTitle:") {
                object->titleObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "attributedTitle" ||
                selector == "attributedTitleForState:") {
                frame.generalPurpose[0] = object->titleObject;
                return core::Status::ok();
            }
            if (selector == "setAttributedTitle:") {
                object->attributedStringObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "action") {
                frame.generalPurpose[0] = object->actionObject;
                return core::Status::ok();
            }
            if (selector == "setAction:") {
                object->actionObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "target") {
                frame.generalPurpose[0] = object->targetObject;
                return core::Status::ok();
            }
            if (selector == "setTarget:") {
                object->targetObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "keyEquivalent" ||
                selector == "userKeyEquivalent") {
                frame.generalPurpose[0] = object->keyEquivalentObject;
                return core::Status::ok();
            }
            if (selector == "setKeyEquivalent:") {
                object->keyEquivalentObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "keyEquivalentModifierMask") {
                frame.generalPurpose[0] = object->menuItemModifierMask;
                return core::Status::ok();
            }
            if (selector == "setKeyEquivalentModifierMask:") {
                object->menuItemModifierMask = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "submenu") {
                frame.generalPurpose[0] = object->submenuObject;
                return core::Status::ok();
            }
            if (selector == "setSubmenu:") {
                object->submenuObject = frame.generalPurpose[2];
                if (auto* submenu = objectForToken(
                        frame.generalPurpose[2]);
                    submenu != nullptr) {
                    submenu->menuObject = object->menuObject;
                }
                return core::Status::ok();
            }
            if (selector == "hasSubmenu") {
                frame.generalPurpose[0] =
                    object->submenuObject != 0 ? 1U : 0U;
                return core::Status::ok();
            }
            if (selector == "menu") {
                frame.generalPurpose[0] = object->menuObject;
                return core::Status::ok();
            }
            if (selector == "setMenu:") {
                object->menuObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "image") {
                frame.generalPurpose[0] = object->imageObject;
                return core::Status::ok();
            }
            if (selector == "setImage:") {
                object->imageObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "isEnabled" ||
                selector == "isEnabledForState:") {
                frame.generalPurpose[0] =
                    object->menuItemEnabled ? 1U : 0U;
                return core::Status::ok();
            }
            if (selector == "setEnabled:") {
                object->menuItemEnabled =
                    frame.generalPurpose[2] != 0 ? 1 : 0;
                return core::Status::ok();
            }
            if (selector == "isHidden") {
                frame.generalPurpose[0] =
                    object->menuItemHidden ? 1U : 0U;
                return core::Status::ok();
            }
            if (selector == "setHidden:") {
                object->menuItemHidden =
                    frame.generalPurpose[2] != 0 ? 1 : 0;
                return core::Status::ok();
            }
            if (selector == "state") {
                frame.generalPurpose[0] =
                    static_cast<uint64_t>(object->menuItemState);
                return core::Status::ok();
            }
            if (selector == "setState:") {
                object->menuItemState =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                return core::Status::ok();
            }
            if (selector == "tag") {
                frame.generalPurpose[0] =
                    static_cast<uint64_t>(object->menuItemTag);
                return core::Status::ok();
            }
            if (selector == "setTag:") {
                object->menuItemTag =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                return core::Status::ok();
            }
            if (selector == "representedObject") {
                frame.generalPurpose[0] = object->representedObject;
                return core::Status::ok();
            }
            if (selector == "setRepresentedObject:") {
                object->representedObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "toolTip") {
                frame.generalPurpose[0] = object->toolTipObject;
                return core::Status::ok();
            }
            if (selector == "setToolTip:") {
                object->toolTipObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "identifier" ||
                selector == "accessibilityIdentifier") {
                frame.generalPurpose[0] = object->identifierObject;
                return core::Status::ok();
            }
            if (selector == "setIdentifier:") {
                object->identifierObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "indentationLevel") {
                frame.generalPurpose[0] =
                    static_cast<uint64_t>(object->menuItemIndentationLevel);
                return core::Status::ok();
            }
            if (selector == "setIndentationLevel:") {
                object->menuItemIndentationLevel =
                    static_cast<int64_t>(frame.generalPurpose[2]);
                return core::Status::ok();
            }
            if (selector == "isAlternate") {
                frame.generalPurpose[0] =
                    object->menuItemAlternate ? 1U : 0U;
                return core::Status::ok();
            }
            if (selector == "setAlternate:") {
                object->menuItemAlternate =
                    frame.generalPurpose[2] != 0 ? 1 : 0;
                return core::Status::ok();
            }
            if (selector == "isSectionHeader") {
                frame.generalPurpose[0] =
                    object->menuItemSectionHeader ? 1U : 0U;
                return core::Status::ok();
            }
            if (selector == "accessibilityTitle") {
                frame.generalPurpose[0] = object->accessibilityTitleObject != 0
                    ? object->accessibilityTitleObject : object->titleObject;
                return core::Status::ok();
            }
            if (selector == "setAccessibilityTitle:") {
                object->accessibilityTitleObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "_setKeyEquivalentDisplayOverride:") {
                return core::Status::ok();
            }
            if (selector == "isSeparatorItem") {
                frame.generalPurpose[0] =
                    object->menuItemSeparator ? 1U : 0U;
                return core::Status::ok();
            }
            if (selector == "setSeparatorItem:") {
                object->menuItemSeparator =
                    frame.generalPurpose[2] != 0 ? 1 : 0;
                return core::Status::ok();
            }
            if (selector == "setView:" || selector == "view" ||
                selector == "setMixed:" || selector == "setOnStateImage:" ||
                selector == "setOffStateImage:" ||
                selector == "setAllowsKeyEquivalentWhenHidden:") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
        }
        if (receiverClassMatches(receiver, state().windowControllerClass)) {
            if (selector == "init" || selector == "initWithCoder:") {
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "initWithWindowNibName:" ||
                selector == "initWithWindowNibPath:") {
                object->nibNameObject = frame.generalPurpose[2];
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "initWithWindowNibName:owner:" ||
                selector == "initWithWindowNibPath:owner:") {
                object->nibNameObject = frame.generalPurpose[2];
                object->ownerObject = frame.generalPurpose[3];
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "initWithWindow:") {
                object->windowObject = frame.generalPurpose[2];
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "window") {
                uint64_t windowToken = 0;
                auto status = ensureWindowControllerWindow(object, windowToken);
                if (!status) return status;
                frame.generalPurpose[0] = windowToken;
                return core::Status::ok();
            }
            if (selector == "setWindow:") {
                object->windowObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "document") {
                frame.generalPurpose[0] = object->documentObject;
                return core::Status::ok();
            }
            if (selector == "setDocument:") {
                object->documentObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "owner") {
                frame.generalPurpose[0] = object->ownerObject;
                return core::Status::ok();
            }
            if (selector == "windowWillLoad" || selector == "windowDidLoad" ||
                selector == "loadWindow" || selector == "close" ||
                selector == "setDocumentEdited:") {
                return core::Status::ok();
            }
            if (selector == "showWindow:" || selector == "showWindow") {
                uint64_t windowToken = 0;
                auto status = ensureWindowControllerWindow(object, windowToken);
                if (!status) return status;
                if (auto* window = objectForToken(windowToken);
                    window != nullptr &&
                    window->kind == HostClassKind::Window) {
                    MosaicAppKitWindowSemanticOrderFront(
                        &window->windowSemantic);
                    if (window->platformWindow != nullptr) {
                        presenter.present(window->platformWindow);
                    }
                }
                return core::Status::ok();
            }
        }
        if (receiverClassMatches(receiver, state().viewControllerClass)) {
            if (selector == "init" || selector == "initWithCoder:" ||
                selector == "initWithNibName:" ||
                selector == "initWithNibName:bundle:") {
                if (selector == "initWithNibName:" ||
                    selector == "initWithNibName:bundle:") {
                    object->nibNameObject = frame.generalPurpose[2];
                }
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "initWithRootView:") {
                object->rootViewObject = frame.generalPurpose[2];
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "initWithCoder:rootView:") {
                object->rootViewObject = frame.generalPurpose[3];
                frame.generalPurpose[0] = receiver;
                return core::Status::ok();
            }
            if (selector == "rootView") {
                frame.generalPurpose[0] = object->rootViewObject;
                return core::Status::ok();
            }
            if (selector == "setRootView:") {
                object->rootViewObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "loadView" || selector == "viewDidLoad" ||
                selector == "viewWillAppear" || selector == "viewDidAppear") {
                return core::Status::ok();
            }
            if (selector == "view") {
                uint64_t viewToken = 0;
                auto status =
                    ensureViewControllerView(receiver, object, viewToken);
                if (!status) return status;
                frame.generalPurpose[0] = viewToken;
                return core::Status::ok();
            }
            if (selector == "setView:") {
                object->viewObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "title") {
                frame.generalPurpose[0] = object->titleObject;
                return core::Status::ok();
            }
            if (selector == "setTitle:") {
                object->titleObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "representedObject") {
                frame.generalPurpose[0] = object->representedObject;
                return core::Status::ok();
            }
            if (selector == "setRepresentedObject:") {
                object->representedObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "preferredContentSize") {
                setVectorSize(frame, object->preferredContentSize);
                return core::Status::ok();
            }
            if (selector == "setPreferredContentSize:") {
                object->preferredContentSize = vectorSize(frame);
                return core::Status::ok();
            }
            if (selector == "viewWillAppear" || selector == "viewDidAppear" ||
                selector == "viewWillDisappear" ||
                selector == "viewDidDisappear" || selector == "viewWillLayout" ||
                selector == "viewDidLayout") {
                return core::Status::ok();
            }
            if (selector == "addChildViewController:") {
                const uint64_t child = frame.generalPurpose[2];
                if (child != 0) {
                    appendUniqueToken(object->childViewControllers, child);
                    if (auto* childObject = objectForToken(child);
                        childObject != nullptr) {
                        childObject->parentViewControllerObject = receiver;
                    }
                }
                return core::Status::ok();
            }
            if (selector == "removeFromParentViewController") {
                if (auto* parent = objectForToken(
                        object->parentViewControllerObject);
                    parent != nullptr) {
                    eraseToken(parent->childViewControllers, receiver);
                }
                object->parentViewControllerObject = 0;
                return core::Status::ok();
            }
            if (selector == "parentViewController") {
                frame.generalPurpose[0] = object->parentViewControllerObject;
                return core::Status::ok();
            }
            if (selector == "childViewControllers") {
                frame.generalPurpose[0] = ensureTokenArray(
                    object->childViewControllersArrayObject,
                    object->childViewControllers);
                return core::Status::ok();
            }
            if (selector == "presentedViewController") {
                frame.generalPurpose[0] = object->presentedViewControllerObject;
                return core::Status::ok();
            }
            if (selector == "presentViewController:animator:" ||
                selector ==
                    "presentViewController:animator:completionHandler:") {
                object->presentedViewControllerObject = frame.generalPurpose[2];
                return core::Status::ok();
            }
            if (selector == "dismissViewController:" ||
                selector == "dismissViewControllerAnimated:completionHandler:" ||
                selector == "dismissController:") {
                object->presentedViewControllerObject = 0;
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
        }
        if (receiverIsAttributedString(receiver)) {
            if (selector == "initWithString:") {
                object->stringObject = frame.generalPurpose[2];
                const auto text =
                    guestConstantString(frame, frame.generalPurpose[2]);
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
        if (object->windowTitleText.has_value()) {
            presenter.setTitleUTF8(object->platformWindow,
                                    *object->windowTitleText);
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "center" || selector == "orderBack:" ||
        selector == "performWindowDragWithEvent:" || selector == "sendEvent:") {
        return core::Status::ok();
    }
    if (selector == "contentView") {
        auto status = ensureWindowContentView(object, receiver);
        if (!status) return status;
        frame.generalPurpose[0] = object->contentViewObject;
        return core::Status::ok();
    }
    if (selector == "setContentView:") {
        const uint64_t contentToken = frame.generalPurpose[2];
        const bool changed = object->contentViewObject != contentToken;
        if (changed) {
            if (object->contentViewObject != 0) {
                detachWindowContentView(object->contentViewObject);
            }
            object->contentViewObject = contentToken;
        }
        if (auto* content = objectForToken(contentToken); content != nullptr) {
            const bool hadPlatformView = content->platformView != nullptr;
            auto status = attachWindowContentView(
                receiver, object, contentToken, hadPlatformView && changed, true);
            if (!status) return status;
        }
        return core::Status::ok();
    }
    if (selector == "setTitle:") {
        object->titleObject = frame.generalPurpose[2];
        const auto title = guestConstantString(frame, frame.generalPurpose[2]);
        if (title.has_value()) {
            object->windowTitleText = *title;
            if (object->platformWindow != nullptr) {
                presenter.setTitleUTF8(object->platformWindow, *title);
            }
        }
        return core::Status::ok();
    }
    if (selector == "title") {
        frame.generalPurpose[0] = object->titleObject;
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
    if (selector == "setFrameOrigin:" || selector == "setFrameTopLeftPoint:") {
        auto rect = MosaicAppKitWindowSemanticFrame(&semantic);
        rect.x = vectorDouble(frame, 0);
        const double y = vectorDouble(frame, 1);
        rect.y = selector == "setFrameTopLeftPoint:" ? y - rect.height : y;
        MosaicAppKitWindowSemanticSetFrame(&semantic, rect);
        presenter.setWindowFrame(object->platformWindow, platformRect(rect));
        return core::Status::ok();
    }
    if (selector == "cascadeTopLeftFromPoint:") {
        return core::Status::ok();
    }
    if (selector == "contentViewController") {
        frame.generalPurpose[0] = object->contentViewControllerObject;
        return core::Status::ok();
    }
    if (selector == "setContentViewController:") {
        const uint64_t controllerToken = frame.generalPurpose[2];
        object->contentViewControllerObject = controllerToken;
        if (controllerToken != 0 &&
            receiverClassMatches(controllerToken, state().viewControllerClass)) {
            if (auto* controller = objectForToken(controllerToken);
                controller != nullptr) {
                uint64_t controllerView = 0;
                auto status = ensureViewControllerView(
                    controllerToken, controller, controllerView);
                if (!status) return status;
                if (controllerView != 0) {
                    if (object->contentViewObject != controllerView) {
                        if (object->contentViewObject != 0) {
                            detachWindowContentView(object->contentViewObject);
                        }
                        object->contentViewObject = controllerView;
                    }
                    status = attachWindowContentView(
                        receiver, object, controllerView, true, true);
                    if (!status) return status;
                }
            }
        }
        return core::Status::ok();
    }
    if (selector == "isRestorable") {
        frame.generalPurpose[0] = object->restorable;
        return core::Status::ok();
    }
    if (selector == "setRestorable:") {
        object->restorable = frame.generalPurpose[2] != 0 ? 1 : 0;
        return core::Status::ok();
    }
    if (selector == "setFrameAutosaveName:") {
        object->frameAutosaveNameObject = frame.generalPurpose[2];
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "frameAutosaveName") {
        frame.generalPurpose[0] = object->frameAutosaveNameObject;
        return core::Status::ok();
    }
    if (selector == "saveFrameUsingName:") {
        frame.generalPurpose[0] = 1;
        return core::Status::ok();
    }
    if (selector == "isDocumentEdited") {
        frame.generalPurpose[0] = object->documentEdited;
        return core::Status::ok();
    }
    if (selector == "setDocumentEdited:") {
        object->documentEdited = frame.generalPurpose[2] != 0 ? 1 : 0;
        return core::Status::ok();
    }
    if (selector == "setMovableByWindowBackground:") {
        object->movableByWindowBackground =
            frame.generalPurpose[2] != 0 ? 1 : 0;
        return core::Status::ok();
    }
    if (selector == "isMovableByWindowBackground") {
        frame.generalPurpose[0] = object->movableByWindowBackground;
        return core::Status::ok();
    }
    if (selector == "setBackgroundColor:") {
        object->backgroundColorObject = frame.generalPurpose[2];
        return core::Status::ok();
    }
    if (selector == "toolbar") {
        frame.generalPurpose[0] = object->toolbarObject;
        return core::Status::ok();
    }
    if (selector == "setToolbar:") {
        object->toolbarObject = frame.generalPurpose[2];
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
        const auto status = ensureWindowPlatformSurface(object, true);
        if (!status) return status;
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
        frame.generalPurpose[0] = object->backgroundColorObject;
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
        const auto status = ensureWindowPlatformSurface(object, true);
        if (!status) return status;
        if (object->platformWindow != nullptr) {
            presenter.minimize(object->platformWindow);
        }
        return core::Status::ok();
    }
    if (selector == "deminiaturize:") {
        MosaicAppKitWindowSemanticSetMiniaturized(&semantic, 0);
        MosaicAppKitWindowSemanticOrderFront(&semantic);
        const auto status = ensureWindowPlatformSurface(object, true);
        if (!status) return status;
        if (object->platformWindow != nullptr) {
            presenter.restore(object->platformWindow);
            presenter.present(object->platformWindow);
        }
        return core::Status::ok();
    }
    if (selector == "isZoomed") {
        frame.generalPurpose[0] = MosaicAppKitWindowSemanticIsZoomed(&semantic);
        return core::Status::ok();
    }
    if (selector == "zoom:") {
        MosaicAppKitWindowSemanticToggleZoom(&semantic);
        const auto status = ensureWindowPlatformSurface(object, true);
        if (!status) return status;
        if (object->platformWindow != nullptr) {
            presenter.setZoomed(
                object->platformWindow,
                MosaicAppKitWindowSemanticIsZoomed(&semantic) != 0);
        }
        return core::Status::ok();
    }
    if (selector == "toggleFullScreen:") {
        const bool entering = MosaicAppKitWindowSemanticToggleFullScreen(&semantic) != 0;
        const auto status = ensureWindowPlatformSurface(object, true);
        if (!status) return status;
        if (object->platformWindow != nullptr) {
            presenter.setFullScreen(object->platformWindow, entering);
        }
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
            const auto status = ensureWindowPlatformSurface(sheet, true);
            if (!status) return status;
            MosaicAppKitWindowSemanticAttachSheet(&semantic, sheetToken);
            MosaicAppKitWindowSemanticSetSheetParent(&sheet->windowSemantic, receiver);
            MosaicAppKitWindowSemanticOrderFront(&sheet->windowSemantic);
            if (sheet->platformWindow != nullptr) {
                presenter.present(sheet->platformWindow);
            }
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
        bindPlatformSemantic(button, hostButton);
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
    const auto isInitOrArcSelector = [selector] {
        return selector == "init" || selector == "dealloc" ||
            selector == "release" || selector == "autorelease" ||
            selector == "retain";
    };
    std::string superClassName;
    const bool hasSuperClassName =
        objc::windowsRuntimeClassName(superClassToken, superClassName);
    const bool isDocumentControllerSuper =
        hasSuperClassName && superClassName == "NSDocumentController";
    if (isDocumentControllerSuper && selector == "sharedDocumentController") {
        uint64_t objectToken = 0;
        auto status = sharedDocumentControllerForClass(receiver, objectToken);
        if (!status) return status;
        frame.generalPurpose[0] = objectToken;
        handled = true;
        return core::Status::ok();
    }
    const auto superKind = appKitClassKindForToken(superClassToken);
    if (receiver != 0 && objectForToken(receiver) == nullptr &&
        !objc::windowsObjectIsClass(receiver)) {
        std::optional<HostClassKind> receiverKind;
        uint64_t receiverClass = 0;
        if (objc::windowsHostObjectClass(receiver, receiverClass)) {
            receiverKind = appKitClassKindForToken(receiverClass);
        }
        if (!receiverKind.has_value() &&
            objc::windowsObjectClassToken(receiver, receiverClass)) {
            receiverKind = appKitClassKindForToken(receiverClass);
        }
        if (!receiverKind.has_value()) receiverKind = superKind;
        if (!receiverKind.has_value() && isDocumentControllerSuper) {
            receiverKind = HostClassKind::Generic;
        }
        if (receiverKind.has_value()) {
            auto status = registerObject(receiver, *receiverKind);
            if (!status) return status;
        }
    }
    if (isInitOrArcSelector()) {
        frame.generalPurpose[0] = receiver;
        handled = true;
        return core::Status::ok();
    }
    if (!superKind.has_value()) return core::Status::ok();
    bool dispatched = false;
    auto status = dispatchWin32AppKitMessage(frame, dispatched);
    if (!status) return status;
    handled = dispatched;
    return core::Status::ok();
}

}  // namespace mosaic::appkit::detail

namespace mosaic::appkit {

bool appKitColorComponents(uint64_t objectToken, double components[4]) {
    if (components == nullptr) return false;
    auto* object = detail::objectForToken(objectToken);
    if (object == nullptr || object->isColorObject == 0) return false;
    for (size_t index = 0; index < 4; ++index) {
        components[index] = object->colorComponents[index];
    }
    return true;
}

bool appKitFontMetrics(uint64_t objectToken, double& fontSize, int& fontWeight,
                       std::string& fontFamily) {
    auto* object = detail::objectForToken(objectToken);
    if (object == nullptr || object->fontSize <= 0.0) return false;
    fontSize = object->fontSize;
    fontWeight = object->fontWeight;
    fontFamily = object->fontFamily;
    return true;
}

}  // namespace mosaic::appkit

#endif
