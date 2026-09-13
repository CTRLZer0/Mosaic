#include <mosaic/android/AndroidBinaryXml.h>

#include <cassert>
#include <cstdint>
#include <string>
#include <vector>

using namespace mosaic::android;

namespace {
void put16(std::vector<uint8_t>& b, size_t o, uint16_t v) {
    b[o] = static_cast<uint8_t>(v); b[o + 1] = static_cast<uint8_t>(v >> 8u);
}
void put32(std::vector<uint8_t>& b, size_t o, uint32_t v) {
    for (size_t i = 0; i < 4; ++i) b[o + i] = static_cast<uint8_t>(v >> (i * 8u));
}
void align4(std::vector<uint8_t>& b) { while ((b.size() & 3u) != 0) b.push_back(0); }

std::vector<uint8_t> stringPool(const std::vector<std::string>& strings) {
    std::vector<uint8_t> out(28 + strings.size() * 4u, 0);
    put16(out, 0, 0x0001); put16(out, 2, 28);
    put32(out, 8, static_cast<uint32_t>(strings.size())); put32(out, 16, 0x100);
    const uint32_t stringsStart = static_cast<uint32_t>(out.size()); put32(out, 20, stringsStart);
    std::vector<uint32_t> offsets;
    for (const auto& s : strings) {
        offsets.push_back(static_cast<uint32_t>(out.size()) - stringsStart);
        assert(s.size() < 0x80); out.push_back(static_cast<uint8_t>(s.size()));
        out.push_back(static_cast<uint8_t>(s.size())); out.insert(out.end(), s.begin(), s.end()); out.push_back(0);
    }
    align4(out); for (size_t i = 0; i < offsets.size(); ++i) put32(out, 28 + i * 4u, offsets[i]);
    put32(out, 4, static_cast<uint32_t>(out.size())); return out;
}

std::vector<uint8_t> buildXml() {
    const auto pool = stringPool({"id", "TextView"});
    std::vector<uint8_t> map(12, 0);
    put16(map, 0, 0x0180); put16(map, 2, 8); put32(map, 4, 12); put32(map, 8, 0x010100d0u);

    std::vector<uint8_t> start(56, 0);
    put16(start, 0, 0x0102); put16(start, 2, 16); put32(start, 4, 56); put32(start, 12, 0xffffffffu);
    put32(start, 16, 0xffffffffu); put32(start, 20, 1); // ns, name
    put16(start, 24, 20); put16(start, 26, 20); put16(start, 28, 1); put16(start, 30, 1);
    const size_t attr = 36;
    put32(start, attr, 0xffffffffu); put32(start, attr + 4, 0); put32(start, attr + 8, 0xffffffffu);
    put16(start, attr + 12, 8); start[attr + 15] = 0x01; put32(start, attr + 16, 0x7f020000u);

    std::vector<uint8_t> end(24, 0);
    put16(end, 0, 0x0103); put16(end, 2, 16); put32(end, 4, 24); put32(end, 12, 0xffffffffu);
    put32(end, 16, 0xffffffffu); put32(end, 20, 1);

    std::vector<uint8_t> xml(8, 0); put16(xml, 0, 0x0003); put16(xml, 2, 8);
    xml.insert(xml.end(), pool.begin(), pool.end()); xml.insert(xml.end(), map.begin(), map.end());
    xml.insert(xml.end(), start.begin(), start.end()); xml.insert(xml.end(), end.begin(), end.end());
    put32(xml, 4, static_cast<uint32_t>(xml.size())); return xml;
}
}

int main() {
    std::shared_ptr<AndroidBinaryXmlDocument> doc;
    auto status = AndroidBinaryXmlDocument::parse(buildXml(), doc);
    assert(status && doc && doc->nodeCount() == 1);
    const auto* root = doc->root(); assert(root && root->name == "TextView");
    assert(root->attributes.size() == 1);
    const auto& id = root->attributes[0];
    assert(id.name == "id" && id.resourceID == 0x010100d0u);
    assert(id.dataType == 0x01 && id.data == 0x7f020000u);
    return 0;
}
