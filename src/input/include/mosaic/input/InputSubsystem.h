#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace mosaic::input {

enum class PointerType {
    Mouse,
    Trackpad,
    Pencil,
    Touch,
};

enum class EventType {
    KeyDown,
    KeyUp,
    PointerMoved,
    PointerDown,
    PointerUp,
    ScrollWheel,
    DragUpdate,
};

struct InputEvent {
    EventType type = EventType::PointerMoved;
    PointerType pointer = PointerType::Mouse;
    double x = 0.0;
    double y = 0.0;
    uint32_t keyCode = 0;
    uint32_t modifierFlags = 0;
};

class InputSubsystem {
public:
    void postEvent(const InputEvent& event);
    size_t pendingEvents() const { return queue_.size(); }
    std::vector<InputEvent> takePendingEvents();
    void clear();

private:
    std::vector<InputEvent> queue_;
};

}  // namespace mosaic::input
