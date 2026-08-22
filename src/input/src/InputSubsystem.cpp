#include <mosaic/input/InputSubsystem.h>

namespace mosaic::input {

void InputSubsystem::postEvent(const InputEvent& event) {
    queue_.push_back(event);
}

}  // namespace mosaic::input
