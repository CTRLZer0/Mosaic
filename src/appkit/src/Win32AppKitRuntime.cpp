// Mosaic — Win32 host objects for the AppKit compatibility surface.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32AppKitRuntime.h"

#if defined(_WIN32)

#include "PlatformWindowPresenter.h"

#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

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
};
struct HostObject {
    HostClassKind kind;
    void* platformWindow = nullptr;
    void* platformView = nullptr;
    uint64_t contentViewObject = 0;
    uint64_t messageTextObject = 0;
    uint64_t informativeTextObject = 0;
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
    uint64_t applicationObject = 0;
    std::mutex mutex;
    std::unordered_map<uint64_t, std::unique_ptr<HostObject>> objects;
};

Win32AppKitState& state() {
    static auto* value = new Win32AppKitState;
    return *value;
}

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
    if (matches(value.viewClass)) {
        return HostClassKind::View;
    }
    if (matches(value.textFieldClass)) {
        return HostClassKind::TextField;
    }
    if (matches(value.buttonClass)) {
        return HostClassKind::Button;
    }
    if (matches(value.eventClass)) {
        return HostClassKind::Event;
    }
    if (matches(value.alertClass)) {
        return HostClassKind::Alert;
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
    status = ensureClass("NSTextField", "NSView", value.textFieldClass);
    if (!status) return status;
    status = ensureClass("NSButton", "NSView", value.buttonClass);
    if (!status) return status;
    status = ensureClass("NSEvent", "NSObject", value.eventClass);
    if (!status) return status;
    status = ensureClass("NSAlert", "NSObject", value.alertClass);
    if (!status) return status;

    void* application = objc::createWindowsHostObject(value.applicationClass);
    value.applicationObject = reinterpret_cast<uint64_t>(application);
    status = registerObject(value.applicationObject, HostClassKind::Application);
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
    return core::Status::ok();
}

uint64_t win32AppKitApplicationSlot() noexcept {
    return reinterpret_cast<uint64_t>(&state().applicationObject);
}

core::Status runWin32ApplicationMain(int argc, uint64_t argv, int& exitCode) {
    (void)argc;
    (void)argv;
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
        if (*kind == HostClassKind::TextField && selector == "labelWithString:") {
            uint64_t objectToken = 0;
            if (!allocateWin32AppKitObject(receiver, objectToken))
                return core::Status::error(core::StatusCode::InternalError, "could not allocate NSTextField");
            auto* object = objectForToken(objectToken);
            object->platformView = presenter.createLabel(nullptr);
            if (const auto text = guestConstantString(frame, frame.generalPurpose[2]); text.has_value())
                presenter.setLabelTextUTF8(object->platformView, *text);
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
        return core::Status::ok();
    }

    HostObject* object = objectForToken(receiver);
    if (object == nullptr) return core::Status::ok();
    handled = true;
    if (selector == "init") {
        frame.generalPurpose[0] = receiver;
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
            presenter.runEventLoop();
        } else if (selector != "activateIgnoringOtherApps:") {
            handled = false;
        }
        return core::Status::ok();
    }
    if (object->kind == HostClassKind::View ||
        object->kind == HostClassKind::TextField ||
        object->kind == HostClassKind::Button) {
        if (selector == "initWithFrame:") {
            const WindowRect rect{vectorDouble(frame, 0), vectorDouble(frame, 1),
                                  vectorDouble(frame, 2), vectorDouble(frame, 3)};
            if (object->kind == HostClassKind::TextField)
                object->platformView = presenter.createLabel(nullptr);
            else if (object->kind == HostClassKind::Button)
                object->platformView = presenter.createButton(nullptr, reinterpret_cast<void*>(receiver));
            else
                object->platformView = presenter.createView(rect);
            presenter.setViewFrame(object->platformView, rect);
            frame.generalPurpose[0] = receiver;
            return core::Status::ok();
        }
        if (selector == "setFrame:") {
            presenter.setViewFrame(object->platformView,
                {vectorDouble(frame, 0), vectorDouble(frame, 1),
                 vectorDouble(frame, 2), vectorDouble(frame, 3)});
            return core::Status::ok();
        }
        if (selector == "addSubview:") {
            if (auto* child = objectForToken(frame.generalPurpose[2]); child != nullptr)
                presenter.addSubview(object->platformView, child->platformView);
            return core::Status::ok();
        }
        if (object->kind == HostClassKind::TextField && selector == "setStringValue:") {
            const auto text = guestConstantString(frame, frame.generalPurpose[2]);
            if (!text.has_value()) return core::Status::error(core::StatusCode::InvalidFormat,
                                                               "NSTextField string is not a readable constant NSString");
            presenter.setLabelTextUTF8(object->platformView, *text);
            return core::Status::ok();
        }
        if (object->kind == HostClassKind::TextField && selector == "setAlignment:") {
            presenter.setLabelAlignment(object->platformView, frame.generalPurpose[2]);
            return core::Status::ok();
        }
        if (object->kind == HostClassKind::Button && selector == "setTitle:") {
            const auto text = guestConstantString(frame, frame.generalPurpose[2]);
            if (!text.has_value()) return core::Status::error(core::StatusCode::InvalidFormat,
                                                               "NSButton title is not a readable constant NSString");
            presenter.setTitleUTF8(object->platformView, *text);
            return core::Status::ok();
        }
        handled = false;
        return core::Status::ok();
    }
    if (object->kind != HostClassKind::Window) {
        handled = false;
        return core::Status::ok();
    }

    if (selector == "initWithContentRect:styleMask:backing:defer:") {

        const WindowRect rect{vectorDouble(frame, 0), vectorDouble(frame, 1),
                              vectorDouble(frame, 2), vectorDouble(frame, 3)};
        object->platformWindow = presenter.createWindow(rect);
        if (object->platformWindow == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Win32 could not create NSWindow host surface");
        }
        frame.generalPurpose[0] = receiver;
        return core::Status::ok();
    }
    if (selector == "center") {
        return core::Status::ok();
    }
    if (selector == "makeKeyAndOrderFront:") {
        presenter.present(object->platformWindow);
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
        }
        frame.generalPurpose[0] = object->contentViewObject;
        return core::Status::ok();
    }
    if (selector == "setTitle:") {
        const auto title = guestConstantString(frame, frame.generalPurpose[2]);
        if (!title.has_value()) return core::Status::error(core::StatusCode::InvalidFormat,
                                                           "NSWindow title is not a readable constant NSString");
        presenter.setTitleUTF8(object->platformWindow, *title);
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

}  // namespace mosaic::appkit::detail

#endif
