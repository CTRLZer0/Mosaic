#include "ArchiveInternal.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <vector>

using namespace mosaic::packaging::archive;
using namespace mosaic::packaging::archive::detail;

namespace {
class MemoryReader final : public SequentialReader {
public:
    explicit MemoryReader(std::vector<std::byte> bytes) : bytes_(std::move(bytes)) {}
    Status read(std::span<std::byte> output, std::size_t& bytesRead) override {
        bytesRead = std::min(output.size(), bytes_.size() - offset_);
        std::copy_n(bytes_.data() + offset_, bytesRead, output.data());
        offset_ += bytesRead;
        return Status::ok();
    }
private:
    std::vector<std::byte> bytes_;
    std::size_t offset_ = 0;
};

void appendAscii(std::vector<std::byte>& out, std::string_view text) {
    for (const char c : text) out.push_back(static_cast<std::byte>(c));
}

std::string hex8(std::uint32_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string result(8, '0');
    for (int index = 7; index >= 0; --index) {
        result[static_cast<std::size_t>(index)] = digits[value & 0xfu];
        value >>= 4u;
    }
    return result;
}

void appendNewc(std::vector<std::byte>& out, std::string_view name,
                std::uint32_t mode, std::string_view data, std::uint32_t inode) {
    appendAscii(out, "070701");
    const std::uint32_t fields[13] = {
        inode, mode, 0, 0, 1, 0, static_cast<std::uint32_t>(data.size()),
        0, 0, 0, 0, static_cast<std::uint32_t>(name.size() + 1), 0,
    };
    for (const auto field : fields) appendAscii(out, hex8(field));
    appendAscii(out, name);
    out.push_back(std::byte{0});
    while ((out.size() & 3u) != 0u) out.push_back(std::byte{0});
    appendAscii(out, data);
    while ((out.size() & 3u) != 0u) out.push_back(std::byte{0});
}

std::vector<std::byte> fixture() {
    std::vector<std::byte> bytes;
    appendNewc(bytes, "hello.txt", 0100644u, "hello", 1);
    appendNewc(bytes, "TRAILER!!!", 0, "", 2);
    return bytes;
}
}  // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() / "mosaic-cpio-security";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);
    const auto escape = root / "escape";
    const auto linked = root / "linked";
    std::filesystem::create_directories(escape);
    std::filesystem::create_directory_symlink(escape, linked, ec);
    assert(!ec);

    MemoryReader input(fixture());
    ExtractOptions options;
    ExtractReport report;
    const auto status = extractCpio(input, linked, options, report);
    assert(!status);
    assert(!std::filesystem::exists(escape / "hello.txt"));

    std::filesystem::remove(linked, ec);
    std::filesystem::remove_all(root, ec);
    std::cout << "cpio extractor security contracts passed\n";
    return 0;
}
