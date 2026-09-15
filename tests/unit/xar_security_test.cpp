/*
 * Mosaic — XAR parser/output security contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/packaging/archive/AppleArchiveUnpacker.h>

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace archive = mosaic::packaging::archive;

namespace {
void be16(std::vector<std::byte>& out, std::size_t off, std::uint16_t value) {
    out[off] = std::byte(value >> 8U);
    out[off + 1] = std::byte(value);
}
void be32(std::vector<std::byte>& out, std::size_t off, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        out[off + i] = std::byte(value >> (24U - i * 8U));
}
void be64(std::vector<std::byte>& out, std::size_t off, std::uint64_t value) {
    for (unsigned i = 0; i < 8; ++i)
        out[off + i] = std::byte(value >> (56U - i * 8U));
}

std::vector<std::byte> zlibStored(std::string_view input) {
    std::vector<std::byte> out{std::byte{0x78}, std::byte{0x01}};
    std::size_t position = 0;
    do {
        const auto amount = std::min<std::size_t>(65535, input.size() - position);
        const bool final = position + amount == input.size();
        out.push_back(final ? std::byte{0x01} : std::byte{0x00});
        const auto len = static_cast<std::uint16_t>(amount);
        const auto nlen = static_cast<std::uint16_t>(~len);
        out.push_back(std::byte(len));
        out.push_back(std::byte(len >> 8U));
        out.push_back(std::byte(nlen));
        out.push_back(std::byte(nlen >> 8U));
        for (std::size_t i = 0; i < amount; ++i)
            out.push_back(std::byte(static_cast<unsigned char>(input[position + i])));
        position += amount;
    } while (position < input.size());
    std::uint32_t a = 1, b = 0;
    for (unsigned char c : input) {
        a = (a + c) % 65521U;
        b = (b + a) % 65521U;
    }
    const std::uint32_t adler = (b << 16U) | a;
    const auto old = out.size();
    out.resize(old + 4);
    be32(out, old, adler);
    return out;
}

std::vector<std::byte> xar(std::string_view xml, std::string_view heap) {
    auto toc = zlibStored(xml);
    std::vector<std::byte> out(28 + toc.size() + heap.size());
    be32(out, 0, 0x78617221U);
    be16(out, 4, 28);
    be16(out, 6, 1);
    be64(out, 8, toc.size());
    be64(out, 16, xml.size());
    be32(out, 24, 0);
    std::memcpy(out.data() + 28, toc.data(), toc.size());
    std::memcpy(out.data() + 28 + toc.size(), heap.data(), heap.size());
    return out;
}

void write(const std::filesystem::path& path, const std::vector<std::byte>& bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    assert(file);
}
std::string read(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
} // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() / "mosaic-xar-security";
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root);
    const std::string validXml =
        "<xar><toc><file><name>Content</name><type>file</type><data>"
        "<offset>0</offset><length>5</length><size>5</size>"
        "<encoding style=\"application/octet-stream\"/></data></file></toc></xar>";
    const auto valid = root / "valid.xar";
    write(valid, xar(validXml, "hello"));

    const auto victim = root / "victim";
    {
        std::ofstream f(victim);
        f << "safe";
    }
    const auto output = root / "member";
    std::filesystem::create_symlink(victim, output, ec);
    assert(!ec);
    auto status = archive::AppleArchiveUnpacker::extractXarMember(valid, "Content", output);
    assert(status && read(victim) == "safe" && read(output) == "hello");
    assert(!std::filesystem::is_symlink(std::filesystem::symlink_status(output)));

    const std::string twoFiles =
        "<xar><toc><file><name>One</name><type>directory</type></file>"
        "<file><name>Content</name><type>file</type><data><offset>0</offset>"
        "<length>5</length><size>5</size></data></file></toc></xar>";
    const auto limited = root / "limited.xar";
    write(limited, xar(twoFiles, "hello"));
    archive::ExtractOptions options;
    options.maxEntries = 1;
    status = archive::AppleArchiveUnpacker::extractXarMember(limited, "Content",
                                                             root / "limited.out", options);
    assert(!status && status.code == archive::ErrorCode::LimitExceeded);

    std::string deep = "<xar><toc>";
    for (unsigned i = 0; i < 257; ++i)
        deep += "<file><name>x</name>";
    deep += "<type>file</type><data><offset>0</offset><length>5</length><size>5</size></data>";
    for (unsigned i = 0; i < 257; ++i)
        deep += "</file>";
    deep += "</toc></xar>";
    const auto nested = root / "nested.xar";
    write(nested, xar(deep, "hello"));
    options.maxEntries = 1000;
    status =
        archive::AppleArchiveUnpacker::extractXarMember(nested, "x", root / "nested.out", options);
    assert(!status && status.code == archive::ErrorCode::LimitExceeded);

    // A full-size parent path followed by another component must not underflow
    // the path-budget subtraction and silently exceed the 64 KiB safety cap.
    const std::string hugeName(64U * 1024U, 'a');
    const std::string longPathXml =
        "<xar><toc><file><name>" + hugeName +
        "</name><type>directory</type><file><name>Content</name><type>file</type><data>"
        "<offset>0</offset><length>5</length><size>5</size></data></file></file></toc></xar>";
    const auto longPath = root / "long-path.xar";
    write(longPath, xar(longPathXml, "hello"));
    status = archive::AppleArchiveUnpacker::extractXarMember(
        longPath, "Content", root / "long-path.out");
    assert(!status && status.code == archive::ErrorCode::LimitExceeded);

    std::filesystem::remove_all(root, ec);
    std::cout << "XAR security contracts passed\n";
}
