// Mosaic — frontend-independent guest window server model.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/windowserver/WindowServer.h>

#include <algorithm>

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

}  // namespace

WindowID WindowServer::createWindow(std::string title, WindowFrame frame) {
    WindowDescriptor descriptor;
    descriptor.id = nextID_++;
    descriptor.title = std::move(title);
    descriptor.frame = frame;
    descriptor.zOrder = nextZOrder_++;
    windows_.push_back(std::move(descriptor));
    return windows_.back().id;
}

core::Status WindowServer::destroyWindow(WindowID id) {
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    windows_.erase(found);
    return core::Status::ok();
}

core::Status WindowServer::setFrame(WindowID id, WindowFrame frame) {
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    if (frame.width < 0.0 || frame.height < 0.0) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "window dimensions cannot be negative");
    }
    found->frame = frame;
    return core::Status::ok();
}

core::Status WindowServer::setVisible(WindowID id, bool visible) {
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    found->visible = visible;
    return core::Status::ok();
}

core::Status WindowServer::focusWindow(WindowID id) {
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    for (auto& window : windows_) window.focused = false;
    found->focused = true;
    found->visible = true;
    found->zOrder = nextZOrder_++;
    return core::Status::ok();
}

core::Status WindowServer::setFullscreen(WindowID id, bool fullscreen) {
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);
    found->fullscreen = fullscreen;
    return core::Status::ok();
}

std::optional<WindowDescriptor> WindowServer::window(WindowID id) const {
    const auto found = findWindow(windows_, id);
    return found == windows_.end() ? std::nullopt : std::optional<WindowDescriptor>(*found);
}

std::vector<WindowDescriptor> WindowServer::windows() const {
    auto result = windows_;
    std::sort(result.begin(), result.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.zOrder < rhs.zOrder;
    });
    return result;
}

std::optional<WindowID> WindowServer::hitTest(double x, double y) const {
    const WindowDescriptor* hit = nullptr;
    for (const auto& window : windows_) {
        if (!window.visible || x < window.frame.x || y < window.frame.y ||
            x > window.frame.x + window.frame.width ||
            y > window.frame.y + window.frame.height) continue;
        if (hit == nullptr || window.zOrder > hit->zOrder) hit = &window;
    }
    return hit == nullptr ? std::nullopt : std::optional<WindowID>(hit->id);
}

bool WindowServer::routeInput(const input::InputEvent& event,
                              const InputHandler& handler) const {
    if (!handler) return false;
    std::optional<WindowID> target;
    switch (event.type) {
        case input::EventType::KeyDown:
        case input::EventType::KeyUp:
            for (const auto& window : windows_) {
                if (window.focused && window.visible) target = window.id;
            }
            break;
        default:
            target = hitTest(event.x, event.y);
            break;
    }
    if (!target.has_value()) return false;
    handler(*target, event);
    return true;
}

}  // namespace mosaic::windowserver
