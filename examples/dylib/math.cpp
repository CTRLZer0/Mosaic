#include <unistd.h>

namespace {

volatile int mathInitialized = 0;

class MathInitializer {
public:
    MathInitializer() { mathInitialized = getpid() > 0 ? 1 : -200; }
};

MathInitializer initializer;

}  // namespace

extern "C" int mosaic_guest_base_value();

extern "C" int mosaic_guest_add(int left, int right) {
    if (mathInitialized != 1) {
        return -200;
    }
    return left + right + mosaic_guest_base_value();
}
