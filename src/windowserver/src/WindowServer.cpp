/*
 * Mosaic — frontend-independent guest window server model.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: authoritative window state, hit testing and normalized input routing.
 * Changelog:
 * - 2026-09-01: consume producer stacking inside the same atomic revision as geometry/focus.
 * - 2026-08-28: apply multi-property mutations atomically and reject non-finite geometry.
 * - 2026-08-28: make state thread-safe, preserve focus invariants and localize pointer input.
 * - 2026-08-27: initial frontend-independent window model.
 */
#include <mosaic/windowserver/WindowServer.h>

#include <algorithm>
#include <cmath>
#include <limits>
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

bool validFrame(const WindowFrame& frame) {
    return std::isfinite(frame.x) && std::isfinite(frame.y) &&
           std::isfinite(frame.width) && std::isfinite(frame.height) &&
           frame.width >= 0.0 && frame.height >= 0.0;
}

bool sameFrame(const WindowFrame& left, const WindowFrame& right) {
    return left.x == right.x && left.y == right.y &&
           left.width == right.width && left.height == right.height;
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
    if (!std::isfinite(x) || !std::isfinite(y)) return nullptr;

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
    if (!validFrame(frame)) return 0;

    std::lock_guard lock(mutex_);
    if (nextID_ == 0 || nextZOrder_ == std::numeric_limits<uint64_t>::max()) return 0;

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

core::Status WindowServer::mutateWindow(WindowID id, WindowMutation mutation) {
    // Validate the complete transaction before taking ownership of any field.
    // A malformed guest update therefore cannot partially modify server state.
    if (mutation.frame.has_value() && !validFrame(*mutation.frame)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "window frame must contain finite, non-negative dimensions");
    }
    if (mutation.zOrder.has_value() &&
        *mutation.zOrder == std::numeric_limits<uint64_t>::max()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "window z-order is outside the supported range");
    }
    if (mutation.focused.value_or(false) && mutation.visible.has_value() &&
        !*mutation.visible) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "a focused window cannot be explicitly hidden");
    }

    std::lock_guard lock(mutex_);
    const auto found = findWindow(windows_, id);
    if (found == windows_.end()) return missing(id);

    // A producer-supplied z-order is already the desired stacking state. Only
    // synthesize a raise when focus changes without an explicit stacking value.
    bool focusRequiresRaise = false;
    if (mutation.focused.value_or(false) && !mutation.zOrder.has_value()) {
        focusRequiresRaise = !found->visible || !found->focused;
        if (!focusRequiresRaise) {
            for (const auto& window : windows_) {
                if (window.id != id && window.focused) {
                    focusRequiresRaise = true;
                    break;
                }
            }
        }
        if (focusRequiresRaise && nextZOrder_ == std::numeric_limits<uint64_t>::max()) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "window z-order counter exhausted");
        }
    }

    bool changed = false;
    bool shouldPromote = false;

    if (mutation.title.has_value() && found->title != *mutation.title) {
        found->title = std::move(*mutation.title);
        changed = true;
    }
    if (mutation.frame.has_value() && !sameFrame(found->frame, *mutation.frame)) {
        found->frame = *mutation.frame;
        changed = true;
    }
    if (mutation.zOrder.has_value() && found->zOrder != *mutation.zOrder) {
        found->zOrder = *mutation.zOrder;
        changed = true;
        if (*mutation.zOrder >= nextZOrder_) nextZOrder_ = *mutation.zOrder + 1;
    }
    if (mutation.fullscreen.has_value() && found->fullscreen != *mutation.fullscreen) {
        found->fullscreen = *mutation.fullscreen;
        changed = true;
    }

    if (mutation.visible.has_value() && found->visible != *mutation.visible) {
        const bool wasFocused = found->focused;
        found->visible = *mutation.visible;
        changed = true;
        if (!found->visible && wasFocused) {
            found->focused = false;
            shouldPromote = true;
        }
    }

    if (mutation.focused.has_value()) {
        if (*mutation.focused) {
            bool focusChanged = !found->focused;
            for (auto& window : windows_) {
                if (window.id == id) continue;
                if (window.focused) {
                    window.focused = false;
                    focusChanged = true;
                }
            }
            if (!found->visible) {
                found->visible = true;
                focusChanged = true;
            }
            if (!found->focused) {
                found->focused = true;
                focusChanged = true;
            }
            if (focusRequiresRaise) {
                found->zOrder = nextZOrder_++;
                focusChanged = true;
            }
            if (focusChanged) changed = true;
            shouldPromote = false;
        } else if (found->focused) {
            found->focused = false;
            changed = true;
            shouldPromote = true;
        }
    }

    if (shouldPromote) promoteTopVisibleWindow(windows_);
    if (changed) ++revision_;
    return core::Status::ok();
}

core::Status WindowServer::setTitle(WindowID id, std::string title) {
    WindowMutation mutation;
    mutation.title = std::move(title);
    return mutateWindow(id, std::move(mutation));
}

core::Status WindowServer::setFrame(WindowID id, WindowFrame frame) {
    WindowMutation mutation;
    mutation.frame = frame;
    return mutateWindow(id, std::move(mutation));
}

core::Status WindowServer::setVisible(WindowID id, bool visible) {
    WindowMutation mutation;
    mutation.visible = visible;
    return mutateWindow(id, std::move(mutation));
}

core::Status WindowServer::focusWindow(WindowID id) {
    WindowMutation mutation;
    mutation.focused = true;
    return mutateWindow(id, std::move(mutation));
}

core::Status WindowServer::setFullscreen(WindowID id, bool fullscreen) {
    WindowMutation mutation;
    mutation.fullscreen = fullscreen;
    return mutateWindow(id, std::move(mutation));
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
