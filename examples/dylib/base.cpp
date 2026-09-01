#include <unistd.h>

namespace {

int initializedBase = -100;
thread_local int guestThreadValue = 73;

class BaseInitializer {
public:
    BaseInitializer() { initializedBase = getpid() > 0 ? 21 : -100; }
};

BaseInitializer initializer;

}  // namespace

extern "C" int mosaic_guest_base_value() {
    return initializedBase;
}

extern "C" int mosaic_guest_reexported_value() {
    return initializedBase;
}

extern "C" int mosaic_guest_thread_exchange(int value) {
    const int previous = guestThreadValue;
    guestThreadValue = value;
    return previous;
}
