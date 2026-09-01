#include <cstdio>
#include <exception>
#include <string_view>

extern "C" void mosaicThrowFromGuestDylib();

int main() {
    try {
        mosaicThrowFromGuestDylib();
    } catch (const std::exception& error) {
        if (std::string_view(error.what()) == "guest exception payload") {
            std::puts("C++ exception crossed guest frames");
            return 0;
        }
    }
    return 1;
}
