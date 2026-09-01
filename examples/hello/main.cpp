#include <iostream>

extern "C" int mosaic_hello_optional_value() __attribute__((weak_import));

int main() {
    if (mosaic_hello_optional_value != nullptr) {
        return 12;
    }
    std::cout << "Hello from the first Mosaic test app\n";
    return 0;
}
