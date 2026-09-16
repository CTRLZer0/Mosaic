#include <mosaic/nib/NibLoader.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
#include <string>
#include <vector>

namespace {

bool require(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "nib archive contract failed: " << message << '\n';
    return false;
}

void appendU32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xffU));
}

void appendVar(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    while (true) {
        std::uint8_t part = static_cast<std::uint8_t>(value & 0x7fU);
        value >>= 7U;
        if (value == 0U) {
            bytes.push_back(static_cast<std::uint8_t>(part | 0x80U));
            return;
        }
        bytes.push_back(part);
    }
}

void appendText(std::vector<std::uint8_t>& bytes, std::string_view text) {
    appendVar(bytes, static_cast<std::uint32_t>(text.size()));
    bytes.insert(bytes.end(), text.begin(), text.end());
}

std::vector<std::uint8_t> makeArchive() {
    std::vector<std::uint8_t> objects;
    // NSObject(values 0..0), NSString(values 1..1), NSArray(values 2..3).
    appendVar(objects, 0); appendVar(objects, 0); appendVar(objects, 1);
    appendVar(objects, 1); appendVar(objects, 1); appendVar(objects, 1);
    appendVar(objects, 2); appendVar(objects, 2); appendVar(objects, 2);

    std::vector<std::uint8_t> keys;
    appendText(keys, "root"); appendText(keys, "NS.bytes"); appendText(keys, "item");

    std::vector<std::uint8_t> values;
    appendVar(values, 0); values.push_back(10); appendU32(values, 1);
    appendVar(values, 1); values.push_back(8); appendVar(values, 5);
    values.insert(values.end(), {'h','e','l','l','o'});
    appendVar(values, 2); values.push_back(10); appendU32(values, 1);
    appendVar(values, 2); values.push_back(10); appendU32(values, 1);

    std::vector<std::uint8_t> classes;
    for (std::string_view name : {"NSObject", "NSString", "NSArray"}) {
        appendVar(classes, static_cast<std::uint32_t>(name.size() + 1U));
        appendVar(classes, 0);
        classes.insert(classes.end(), name.begin(), name.end());
        classes.push_back(0);
    }

    constexpr std::size_t headerSize = 50;
    const auto objectOffset = static_cast<std::uint32_t>(headerSize);
    const auto keyOffset = objectOffset + static_cast<std::uint32_t>(objects.size());
    const auto valueOffset = keyOffset + static_cast<std::uint32_t>(keys.size());
    const auto classOffset = valueOffset + static_cast<std::uint32_t>(values.size());

    std::vector<std::uint8_t> archive;
    archive.insert(archive.end(), {'N','I','B','A','r','c','h','i','v','e'});
    appendU32(archive, 1); appendU32(archive, 9);
    appendU32(archive, 3); appendU32(archive, objectOffset);
    appendU32(archive, 3); appendU32(archive, keyOffset);
    appendU32(archive, 4); appendU32(archive, valueOffset);
    appendU32(archive, 3); appendU32(archive, classOffset);
    archive.insert(archive.end(), objects.begin(), objects.end());
    archive.insert(archive.end(), keys.begin(), keys.end());
    archive.insert(archive.end(), values.begin(), values.end());
    archive.insert(archive.end(), classes.begin(), classes.end());
    return archive;
}

void writeBytes(const std::filesystem::path& path, std::span<const std::uint8_t> bytes) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

} // namespace

int main() {
    const auto root = std::filesystem::temp_directory_path() / "mosaic-nib-archive-test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    std::filesystem::create_directories(root / "Main.storyboardc", error);
    if (!require(!error, "create fixture directory")) return 1;

    const auto archivePath = root / "root.nib";
    const auto bytes = makeArchive();
    writeBytes(archivePath, bytes);

    mosaic::nib::NibLoader loader;
    mosaic::nib::NibArchive archive;
    auto status = loader.load(archivePath.string(), archive);
    if (!require(static_cast<bool>(status), status.message.c_str())) return 1;
    if (!require(archive.formatVersion == 1 && archive.coderVersion == 9, "archive versions")) return 1;
    if (!require(archive.objects.size() == 3 && archive.values.size() == 4, "archive cardinality")) return 1;
    if (!require(archive.className(1) == "NSString", "class lookup")) return 1;
    const auto text = archive.stringObject(1);
    if (!require(text.has_value() && *text == "hello", "NSString payload")) return 1;
    const auto refs = archive.objectReferences(2, "item");
    if (!require(refs.size() == 2 && refs[0] == 1 && refs[1] == 1, "duplicate array references")) return 1;

    static constexpr std::uint8_t storyboardInfo[] = {0x62, 0x70, 0x6c, 0x69, 0x73, 0x74, 0x30, 0x30, 0xd3, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x5f, 0x10, 0x2a, 0x55, 0x49, 0x53, 0x74, 0x6f, 0x72, 0x79, 0x62, 0x6f, 0x61, 0x72, 0x64, 0x44, 0x65, 0x73, 0x69, 0x67, 0x6e, 0x61, 0x74, 0x65, 0x64, 0x45, 0x6e, 0x74, 0x72, 0x79, 0x50, 0x6f, 0x69, 0x6e, 0x74, 0x49, 0x64, 0x65, 0x6e, 0x74, 0x69, 0x66, 0x69, 0x65, 0x72, 0x5f, 0x10, 0x13, 0x55, 0x49, 0x53, 0x74, 0x6f, 0x72, 0x79, 0x62, 0x6f, 0x61, 0x72, 0x64, 0x56, 0x65, 0x72, 0x73, 0x69, 0x6f, 0x6e, 0x5f, 0x10, 0x25, 0x55, 0x49, 0x56, 0x69, 0x65, 0x77, 0x43, 0x6f, 0x6e, 0x74, 0x72, 0x6f, 0x6c, 0x6c, 0x65, 0x72, 0x49, 0x64, 0x65, 0x6e, 0x74, 0x69, 0x66, 0x69, 0x65, 0x72, 0x73, 0x54, 0x6f, 0x4e, 0x69, 0x62, 0x4e, 0x61, 0x6d, 0x65, 0x73, 0x54, 0x72, 0x6f, 0x6f, 0x74, 0x10, 0x01, 0xd2, 0x04, 0x07, 0x08, 0x07, 0x58, 0x73, 0x65, 0x74, 0x74, 0x69, 0x6e, 0x67, 0x73, 0x5f, 0x10, 0x15, 0x55, 0x49, 0x56, 0x69, 0x65, 0x77, 0x43, 0x6f, 0x6e, 0x74, 0x72, 0x6f, 0x6c, 0x6c, 0x65, 0x72, 0x2d, 0x72, 0x6f, 0x6f, 0x74, 0x08, 0x0f, 0x3c, 0x52, 0x7a, 0x7f, 0x81, 0x86, 0x8f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa7};
    writeBytes(root / "Main.storyboardc" / "Info.plist", storyboardInfo);
    mosaic::nib::StoryboardManifest manifest;
    status = loader.loadStoryboardManifest((root / "Main.storyboardc").string(), manifest);
    if (!require(static_cast<bool>(status), status.message.c_str())) return 1;
    if (!require(manifest.designatedEntryPointIdentifier == "root", "storyboard entry point")) return 1;
    const auto nibName = manifest.nibNameForIdentifier("root");
    if (!require(nibName.has_value() && *nibName == "UIViewController-root", "storyboard nib mapping")) return 1;

    std::filesystem::remove_all(root, error);
    return 0;
}
