#include <iostream>

extern "C" int mosaic_guest_add(int left, int right);

int main() {
    const int result = mosaic_guest_add(19, 23);
    if (result != 42) {
        return 13;
    }
    std::cout << "guest dylib returned " << result << '\n';
    return 0;
}
