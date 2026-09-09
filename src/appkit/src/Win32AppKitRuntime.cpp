// Mosaic — Win32 host objects for the AppKit compatibility surface.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32AppKitRuntime.h"

#if defined(_WIN32)

#include "PlatformWindowPresenter.h"

#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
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
};
struct HostObject {
    HostClassKind kind;
    void* platformWindow = nullptr;
    void* platformView = nullptr;
};

struct Win32AppKitState {
    void* objectClass = nullptr;
    void* applicationClass = nullptr;
    void* windowClass = nullptr;
    void* viewClass = nullptr;
    void* textFieldClass = nullptr;
    void* buttonClass = nullptr;
    void* eventClass = nullptr;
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
    if (token == reinterpret_cast<uint64_t>(value.applicationClass)) {
        return HostClassKind::Application;
    }
    if (token == reinterpret_cast<uint64_t>(value.windowClass)) {
        return HostClassKind::Window;
    }
    if (token == reinterpret_cast<uint64_t>(value.viewClass)) {
        return HostClassKind::View;
    }
    if (token == reinterpret_cast<uint64_t>(value.textFieldClass)) {
        return HostClassKind::TextField;
    }
    if (token == reinterpret_cast<uint64_t>(value.buttonClass)) {
        return HostClassKind::Button;
    }
    if (token == reinterpret_cast<uint64_t>(value.eventClass)) {
        return HostClassKind::Event;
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
        if (*kind == HostClassKind::Application &&
            selector == "sharedApplication") {
            frame.generalPurpose[0] = state().applicationObject;
            handled = true;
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
    if (object->kind == HostClassKind::Application) {
        if (selector == "run") {
            presenter.runEventLoop();
        } else if (selector != "activateIgnoringOtherApps:") {
            handled = false;
        }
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
        frame.generalPurpose[0] = reinterpret_cast<uint64_t>(
            presenter.windowContentView(object->platformWindow));
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

}  // namespace mosaic::appkit::detail

#endif
