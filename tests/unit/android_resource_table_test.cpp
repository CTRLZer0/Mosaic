#include <mosaic/android/AndroidResourceTable.h>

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
        out.push_back(static_cast<uint8_t>(s.size()));
        out.insert(out.end(), s.begin(), s.end()); out.push_back(0);
    }
    align4(out);
    for (size_t i = 0; i < offsets.size(); ++i) put32(out, 28 + i * 4u, offsets[i]);
    put32(out, 4, static_cast<uint32_t>(out.size()));
    return out;
}

std::vector<uint8_t> simpleType(uint8_t typeID, uint32_t keyIndex,
                                uint8_t dataType, uint32_t data) {
    constexpr uint16_t header = 84; constexpr uint32_t entriesStart = 88;
    std::vector<uint8_t> out(entriesStart + 16, 0);
    put16(out, 0, 0x0201); put16(out, 2, header); put32(out, 4, out.size());
    out[8] = typeID; put32(out, 12, 1); put32(out, 16, entriesStart);
    put32(out, 20, 64); // ResTable_config::size, all remaining config bytes zero.
    put32(out, header, 0); // entry offset
    put16(out, entriesStart, 8); put32(out, entriesStart + 4, keyIndex);
    put16(out, entriesStart + 8, 8); out[entriesStart + 11] = dataType;
    put32(out, entriesStart + 12, data);
    return out;
}

std::vector<uint8_t> buildTable() {
    const auto values = stringPool({"hello", "res/layout/main.xml"});
    const auto types = stringPool({"string", "layout", "alias"});
    const auto keys = stringPool({"greeting", "main", "greeting_alias"});
    const auto stringType = simpleType(1, 0, 0x03, 0);
    const auto layoutType = simpleType(2, 1, 0x03, 1);
    const auto aliasType = simpleType(3, 2, 0x01, 0x7f010000u);

    constexpr uint16_t packageHeader = 288;
    const uint32_t packageSize = packageHeader + types.size() + keys.size() +
                                 stringType.size() + layoutType.size() + aliasType.size();
    std::vector<uint8_t> package(packageHeader, 0);
    put16(package, 0, 0x0200); put16(package, 2, packageHeader); put32(package, 4, packageSize);
    put32(package, 8, 0x7f);
    const std::string name = "com.example.resources";
    for (size_t i = 0; i < name.size(); ++i) put16(package, 12 + i * 2u, static_cast<uint8_t>(name[i]));
    put32(package, 268, packageHeader);
    put32(package, 276, packageHeader + static_cast<uint32_t>(types.size()));
    package.insert(package.end(), types.begin(), types.end());
    package.insert(package.end(), keys.begin(), keys.end());
    package.insert(package.end(), stringType.begin(), stringType.end());
    package.insert(package.end(), layoutType.begin(), layoutType.end());
    package.insert(package.end(), aliasType.begin(), aliasType.end());

    std::vector<uint8_t> table(12, 0);
    put16(table, 0, 0x0002); put16(table, 2, 12); put32(table, 8, 1);
    table.insert(table.end(), values.begin(), values.end());
    table.insert(table.end(), package.begin(), package.end());
    put32(table, 4, static_cast<uint32_t>(table.size()));
    return table;
}
}

int main() {
    std::shared_ptr<AndroidResourceTable> table;
    auto status = AndroidResourceTable::parse(buildTable(), table);
    assert(status && table && table->entryCount() == 3);

    AndroidResourceEntry entry;
    assert(table->lookup(0x7f010000u, entry));
    assert(entry.typeName == "string" && entry.entryName == "greeting");

    std::string value;
    assert(table->resolveString(0x7f010000u, value)); assert(value == "hello");
    assert(table->resolveFilePath(0x7f020000u, value)); assert(value == "res/layout/main.xml");
    assert(table->resolveString(0x7f030000u, value)); assert(value == "hello");

    AndroidResourceValue resolved;
    assert(table->resolveValue(0x7f030000u, resolved));
    assert(resolved.dataType == 0x03 && resolved.data == 0);
    return 0;
}
