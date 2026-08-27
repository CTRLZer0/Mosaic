#include <mosaic/input/InputSubsystem.h>

namespace mosaic::input {

void InputSubsystem::postEvent(const InputEvent& event) {
    queue_.push_back(event);
}

std::vector<InputEvent> InputSubsystem::takePendingEvents() {
    std::vector<InputEvent> pending;
    pending.swap(queue_);
    return pending;
}

void InputSubsystem::clear() {
    queue_.clear();
}

}  // namespace mosaic::input
