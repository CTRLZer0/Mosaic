#include <stdexcept>

extern "C" [[gnu::noinline]] void mosaicThrowFromGuestDylib() {
    throw std::runtime_error("guest exception payload");
}
