/*
 * Mosaic — frontend-independent guest window server model.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: authoritative guest-window identity, ordering, focus and input routing.
 * Changelog:
 * - 2026-09-01: accept producer-supplied stacking as part of atomic window mutations.
 * - 2026-08-28: add atomic multi-property mutations for presenter-consistent revisions.
 * - 2026-08-28: add thread-safe snapshots, focus invariants and presenter revision state.
 * - 2026-08-27: initial frontend-independent window model.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <mosaic/core/Status.h>
#include <mosaic/input/InputSubsystem.h>

namespace mosaic::windowserver {

using WindowID = uint64_t;

struct WindowFrame {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
};

struct WindowDescriptor {
    WindowID id = 0;
    std::string title;
    WindowFrame frame;
    uint64_t zOrder = 0;
    bool visible = false;
    bool focused = false;
    bool fullscreen = false;
};

/// Optional fields applied as one WindowServer transaction. This is the
/// preferred bridge for AppKit/presenter state changes: consumers never observe
/// an intermediate frame/visibility/focus/stacking combination from one logical
/// guest operation, and one effective transaction increments the revision once.
struct WindowMutation {
    std::optional<std::string> title;
    std::optional<WindowFrame> frame;
    std::optional<uint64_t> zOrder;
    std::optional<bool> visible;
    std::optional<bool> focused;
    std::optional<bool> fullscreen;
};

/// Atomic presenter-facing view of the current desktop state.
///
/// `revision` changes after every effective mutation, allowing UIKit, external
/// display and diagnostic consumers to cheaply ignore stale snapshots without
/// becoming owners of guest-window state themselves.
struct WindowSnapshot {
    uint64_t revision = 0;
    std::vector<WindowDescriptor> windows;
    std::optional<WindowID> focusedWindow;
};

/// Maintains identity, z-order, focus and input routing independently from
/// UIKit/AppKit. The server is the authoritative state owner; platform
/// presenters consume snapshots and must not invent independent focus/z-order
/// state.
class WindowServer {
public:
    WindowID createWindow(std::string title, WindowFrame frame);
    core::Status destroyWindow(WindowID id);

    /// Applies every supplied field under one lock and publishes at most one
    /// revision. Invalid input leaves the window unchanged. A producer may
    /// supply its own z-order when it already owns a stable stacking model
    /// (for example Qt QPA); WindowServer then becomes the single published
    /// stacking source instead of requiring a presenter-side shadow value.
    core::Status mutateWindow(WindowID id, WindowMutation mutation);

    core::Status setTitle(WindowID id, std::string title);
    core::Status setFrame(WindowID id, WindowFrame frame);
    core::Status setVisible(WindowID id, bool visible);
    core::Status focusWindow(WindowID id);
    core::Status setFullscreen(WindowID id, bool fullscreen);

    std::optional<WindowDescriptor> window(WindowID id) const;
    std::vector<WindowDescriptor> windows() const;
    std::optional<WindowID> focusedWindow() const;
    WindowSnapshot snapshot() const;
    std::optional<WindowID> hitTest(double x, double y) const;

    using InputHandler = std::function<void(WindowID, const input::InputEvent&)>;

    /// Routes input using one coherent server snapshot. Pointer-like events are
    /// translated from desktop coordinates into the target window's local
    /// content coordinates. The callback executes after the server lock is
    /// released, so handlers may safely mutate window state.
    bool routeInput(const input::InputEvent& event, const InputHandler& handler) const;

private:
    mutable std::mutex mutex_;
    std::vector<WindowDescriptor> windows_;
    WindowID nextID_ = 1;
    uint64_t nextZOrder_ = 1;
    uint64_t revision_ = 0;
};

}  // namespace mosaic::windowserver
