#include <mosaic/platform/Crypto.h>

#include <array>
#include <cstdint>
#include <iostream>
#include <span>
#include <string_view>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "platform crypto test failed: " << message << '\n';
        std::exit(1);
    }
}
}

int main() {
    const std::array<uint8_t, 3> abc{'a', 'b', 'c'};
    require(mosaic::platform::sha256Hex(abc) ==
                "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
            "SHA-256 hex matches the standard abc vector");
    const std::span<const uint8_t> empty;
    require(mosaic::platform::sha256Hex(empty) ==
                "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
            "SHA-256 hex matches the standard empty vector");
    std::cout << "platform crypto contracts passed\n";
    return 0;
}
