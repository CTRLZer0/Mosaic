/*
 * Mosaic — frontend-independent guest window server model.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: authoritative window state, hit testing and normalized input routing.
 * Changelog:
 * - 2026-08-28: make state thread-safe, preserve focus invariants and localize pointer input.
 * - 2026-08-27: initial frontend-independent window model.
 */
#include <mosaic/windowserver/WindowServer.h>

#include <algorithm>
#include <utility>

namespace mosaic::windowserver {

namespace {

auto findWindow(std::vector<WindowDescriptor>& windows, WindowID id) {
    return std::find_if(windows.begin(), windows.end(), [&](const auto& window) {
        return window.id == id;
    });
}

auto findWindow(const std::vector<WindowDescriptor>& windows, WindowID id) {
    return std::find_if(windows.begin(), windows.end(), [&](const auto& window) {
        return window.id == id;
    });
}

core::Status missing(WindowID id) {
    return core::Status::error(core::StatusCode::NotFound,
                               "window does not exist: " + std::to_string(id));
}

std::vector<WindowDescriptor> orderedWindows(const std::vector<WindowDescriptor>& windows) {
    auto result = windows;
    std::sort(result.begin(), result.end(), [](const auto& lhs, const auto& rhs) {
        if (lhs.zOrder != rhs.zOrder) return lhs.zOrder < rhs.zOrder;
        return lhs.id < rhs.id;
    });
    return result;
}

std::optional<WindowID> focusedWindowID(const std::vector<WindowDescriptor>& windows) {
    const WindowDescriptor* focused = nullptr;
    for (const auto& window : windows) {
        if (!window.visible || !window.focused) continue;
        if (focused == nullptr || window.zOrder > focused->zOrder) focused = &window;
    }
    return focused == nullptr ? std::nullopt : std::optional<WindowID>(focused->id);
}

void promoteTopVisibleWindow(std::vector<WindowDescriptor>& windows) {
    WindowDescriptor* candidate = nullptr;
    for (auto& window : windows) {
        window.focused = false;
        if (!window.visible) continue;
        if (candidate == nullptr || window.zOrder > candidate->zOrder) candidate = &window;
    }
    if (candidate != nullptr) candidate->focused = true;
}

const WindowDescriptor* hitTestWindow(const std::vector<WindowDescriptor>& windows,
                                      double x, double y) {
    const WindowDescriptor* hit = nullptr;
    for (const auto& window : windows) {
        // Use half-open rectangles [origin, origin + size). Adjacent windows
        // therefore cannot both claim a point on their shared right/bottom edge.
        if (!window.visible || window.frame.width <= 0.0 || window.frame.height <= 0.0 ||
            x < window.frame.x || y < window.frame.y ||
            x >= window.frame.x + window.frame.width ||
            y >= window.frame.y + window.frame.height) {
            continue;
        }
        if (hit == nullptr || window.zOrder > hit->zOrder) hit = &window;
    }
    return hit;
}

bool isKeyboardEvent(input::EventType type) {
    return type == input::EventType::KeyDown || type == input::EventType::KeyUp;
}

}  // namespace

WindowID WindowServer::createWindow(std::string title, WindowFrame frame) {
    std::lock_guard lock(mutex_);
    WindowDescriptor descriptor;
    descriptor.id = nextID_++;
    descriptor.title = std::move(title);
    descriptor.frame = frame;
    descriptor.zOrder = nextZOrder_++;
    windows_.push_back(std::move(descriptor));
    ++revision_;
    return windows_.back().id;
}

core::Status WindowServer::destroyWindow(WindowID id) {
    std::lock_guard lock(mutex_);
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    const bool wasFocused = found->focused;
    windows_.erase(found);
    if (wasFocused) promoteTopVisibleWindow(windows_);
    ++revision_;
    return core::Status::ok();
}

core::Status WindowServer::setTitle(WindowID id, std::string title) {
    std::lock_guard lock(mutex_);
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    if (found->title == title) return core::Status::ok();
    found->title = std::move(title);
    ++revision_;
    return core::Status::ok();
}

core::Status WindowServer::setFrame(WindowID id, WindowFrame frame) {
    std::lock_guard lock(mutex_);
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    if (frame.width < 0.0 || frame.height < 0.0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "window dimensions cannot be negative");
    }
    if (found->frame.x == frame.x && found->frame.y == frame.y &&
        found->frame.width == frame.width && found->frame.height == frame.height) {
        return core::Status::ok();
    }
    found->frame = frame;
    ++revision_;
    return core::Status::ok();
}

core::Status WindowServer::setVisible(WindowID id, bool visible) {
    std::lock_guard lock(mutex_);
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    if (found->visible == visible) return core::Status::ok();

    const bool wasFocused = found->focused;
    found->visible = visible;
    if (!visible) {
        found->focused = false;
        if (wasFocused) promoteTopVisibleWindow(windows_);
    }
    ++revision_;
    return core::Status::ok();
}

core::Status WindowServer::focusWindow(WindowID id) {
    std::lock_guard lock(mutex_);
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);

    for (auto& window : windows_) window.focused = false;
    found->focused = true;
    found->visible = true;
    found->zOrder = nextZOrder_++;
    ++revision_;
    return core::Status::ok();
}

core::Status WindowServer::setFullscreen(WindowID id, bool fullscreen) {
    std::lock_guard lock(mutex_);
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    if (found->fullscreen == fullscreen) return core::Status::ok();
    found->fullscreen = fullscreen;
    ++revision_;
    return core::Status::ok();
}

std::optional<WindowDescriptor> WindowServer::window(WindowID id) const {
    std::lock_guard lock(mutex_);
    const auto found = findWindow(windows_, id);
    return found == windows_.end() ? std::nullopt : std::optional<WindowDescriptor>(*found);
}

std::vector<WindowDescriptor> WindowServer::windows() const {
    std::lock_guard lock(mutex_);
    return orderedWindows(windows_);
}

std::optional<WindowID> WindowServer::focusedWindow() const {
    std::lock_guard lock(mutex_);
    return focusedWindowID(windows_);
}

WindowSnapshot WindowServer::snapshot() const {
    std::lock_guard lock(mutex_);
    WindowSnapshot result;
    result.revision = revision_;
    result.windows = orderedWindows(windows_);
    result.focusedWindow = focusedWindowID(windows_);
    return result;
}

std::optional<WindowID> WindowServer::hitTest(double x, double y) const {
    std::lock_guard lock(mutex_);
    const auto* hit = hitTestWindow(windows_, x, y);
    return hit == nullptr ? std::nullopt : std::optional<WindowID>(hit->id);
}

bool WindowServer::routeInput(const input::InputEvent& event,
                              const InputHandler& handler) const {
    if (!handler) return false;

    WindowDescriptor target;
    bool hasTarget = false;
    {
        std::lock_guard lock(mutex_);
        const WindowDescriptor* found = nullptr;
        if (isKeyboardEvent(event.type)) {
            for (const auto& window : windows_) {
                if (!window.visible || !window.focused) continue;
                if (found == nullptr || window.zOrder > found->zOrder) found = &window;
            }
        } else {
            found = hitTestWindow(windows_, event.x, event.y);
        }
        if (found != nullptr) {
            target = *found;
            hasTarget = true;
        }
    }

    if (!hasTarget) return false;

    input::InputEvent routed = event;
    if (!isKeyboardEvent(event.type)) {
        routed.x -= target.frame.x;
        routed.y -= target.frame.y;
    }

    // Never invoke guest or presenter code while holding the server mutex.
    // A callback may legitimately close, hide or focus a window synchronously.
    handler(target.id, routed);
    return true;
}

}  // namespace mosaic::windowserver
