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
} // namespace

int main() {
    const std::array<uint8_t, 3> abc{'a', 'b', 'c'};
    const auto sha1 = mosaic::platform::sha1(abc);
    const std::array<uint8_t, 20> expectedSHA1{0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81,
                                               0x6a, 0xba, 0x3e, 0x25, 0x71, 0x78, 0x50,
                                               0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d};
    require(sha1 == expectedSHA1, "SHA-1 matches the standard abc vector");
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
