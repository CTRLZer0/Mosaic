/*
 * Mosaic — ARM32 export-trie decoder contract tests.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#include <mosaic/loader/MachO32Exports.h>

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

std::filesystem::path writeFixture(const std::vector<uint8_t>& bytes) {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto path = std::filesystem::temp_directory_path() /
                      ("mosaic-arm32-exports-" + std::to_string(nonce) + ".bin");
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    require(static_cast<bool>(stream), "ARM32 export fixture writes to disk");
    return path;
}

} // namespace

int main() {
    using namespace mosaic::loader;

    const std::vector<uint8_t> malformedTrie{0x80U};
    const auto path = writeFixture(malformedTrie);
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } cleanup{path};

    ImageInfo image;
    image.architecture = Architecture::Armv7;
    image.sliceSize = malformedTrie.size();
    image.exportsTrie = LinkeditDataInfo{0U, malformedTrie.size()};
    image.exports.push_back(ExportedSymbol{.name = "_existing"});

    auto status = MachO32Exports::decode(path.string(), image);
    require(!status, "malformed ARM32 export trie is rejected");
    require(image.exports.size() == 1U && image.exports.front().name == "_existing",
            "failed ARM32 export decoding preserves caller state");

    image.exportsTrie.reset();
    status = MachO32Exports::decode(path.string(), image);
    require(static_cast<bool>(status), "missing ARM32 export trie is a valid empty export set");
    require(image.exports.empty(), "successful empty export decoding clears stale exports");

    std::cout << "ARM32 export-trie contracts passed\n";
    return 0;
}
