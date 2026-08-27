#include <mosaic/input/InputSubsystem.h>

#include <algorithm>

namespace mosaic::input {

bool InputSubsystem::isHighFrequency(const InputEvent& event) {
    return event.type == EventType::PointerMoved ||
           event.type == EventType::DragUpdate;
}

void InputSubsystem::postEvent(const InputEvent& event) {
    std::lock_guard lock(mutex_);

    // Pointer updates can arrive once per display refresh (or faster when a
    // trackpad is connected). Keep the latest position instead of retaining a
    // redundant history that starves the guest event loop.
    if (isHighFrequency(event) && !queue_.empty() &&
        isHighFrequency(queue_.back()) &&
        queue_.back().pointer == event.pointer) {
        queue_.back() = event;
        return;
    }

    if (queue_.size() >= kMaxPendingEvents) {
        // Prefer dropping an old motion sample. Key and button transitions
        // remain ordered even while a guest is temporarily stalled.
        const auto motion = std::find_if(queue_.begin(), queue_.end(),
                                         [](const InputEvent& queued) {
                                             return isHighFrequency(queued);
                                         });
        if (motion != queue_.end()) {
            queue_.erase(motion);
        } else if (isHighFrequency(event)) {
            return;
        } else {
            // The queue is full of discrete events. Bound memory while
            // retaining the newest input, which is the least surprising
            // behavior for a stalled guest.
            queue_.pop_front();
        }
    }
    queue_.push_back(event);
}

size_t InputSubsystem::pendingEvents() const {
    std::lock_guard lock(mutex_);
    return queue_.size();
}

std::vector<InputEvent> InputSubsystem::takePendingEvents() {
    std::lock_guard lock(mutex_);
    std::vector<InputEvent> pending;
    pending.reserve(queue_.size());
    while (!queue_.empty()) {
        pending.push_back(queue_.front());
        queue_.pop_front();
    }
    return pending;
}

void InputSubsystem::clear() {
    std::lock_guard lock(mutex_);
    queue_.clear();
}

}  // namespace mosaic::input
