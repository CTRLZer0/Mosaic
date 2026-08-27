// Mosaic — frontend-independent guest window server model.
// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstdint>
#include <functional>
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

/// Maintains identity, z-order, focus and input routing independently from
/// UIKit/AppKit. A platform presenter can consume descriptors to render one
/// or many guest windows without changing runtime code.
class WindowServer {
public:
    WindowID createWindow(std::string title, WindowFrame frame);
    core::Status destroyWindow(WindowID id);
    core::Status setFrame(WindowID id, WindowFrame frame);
    core::Status setVisible(WindowID id, bool visible);
    core::Status focusWindow(WindowID id);
    core::Status setFullscreen(WindowID id, bool fullscreen);

    std::optional<WindowDescriptor> window(WindowID id) const;
    std::vector<WindowDescriptor> windows() const;
    std::optional<WindowID> hitTest(double x, double y) const;

    using InputHandler = std::function<void(WindowID, const input::InputEvent&)>;
    bool routeInput(const input::InputEvent& event, const InputHandler& handler) const;

private:
    std::vector<WindowDescriptor> windows_;
    WindowID nextID_ = 1;
    uint64_t nextZOrder_ = 1;
};

}  // namespace mosaic::windowserver
