/*
 * Mosaic — application installer contracts.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Host-only: builds synthetic bundles and icon sets, so no Apple payload is
 * needed to cover format detection, publication, receipts and removal.
 */
#include <mosaic/installer/ApplicationInstaller.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace mosaic::installer;

namespace {

int failures = 0;

void check(bool condition, const char* what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << "\n";
        ++failures;
    }
}

void writeFile(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary | std::ios::trunc) << text;
}

void writeBytes(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    fs::create_directories(path.parent_path());
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

void appendBE32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<std::uint8_t>(v >> shift));
}

std::vector<std::uint8_t> fakePng(std::uint32_t side) {
    std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};
    appendBE32(png, 13);
    png.insert(png.end(), {'I', 'H', 'D', 'R'});
    appendBE32(png, side);
    appendBE32(png, side);
    png.insert(png.end(), {8, 6, 0, 0, 0, 0, 0, 0, 0});
    return png;
}

std::vector<std::uint8_t> fakeIcns() {
    std::vector<std::vector<std::uint8_t>> entries;
    auto entry = [](const char* type, const std::vector<std::uint8_t>& data) {
        std::vector<std::uint8_t> out(type, type + 4);
        appendBE32(out, static_cast<std::uint32_t>(data.size() + 8));
        out.insert(out.end(), data.begin(), data.end());
        return out;
    };
    entries.push_back(entry("is32", std::vector<std::uint8_t>(32, 0)));  // legacy RLE, skipped
    entries.push_back(entry("ic07", fakePng(128)));
    entries.push_back(entry("ic10", fakePng(1024)));
    entries.push_back(entry("ic08", fakePng(256)));
    std::vector<std::uint8_t> icns{'i', 'c', 'n', 's'};
    std::uint32_t total = 8;
    for (const auto& e : entries) total += static_cast<std::uint32_t>(e.size());
    appendBE32(icns, total);
    for (const auto& e : entries) icns.insert(icns.end(), e.begin(), e.end());
    return icns;
}

fs::path makeBundle(const fs::path& parent, const std::string& name, const std::string& identifier,
                    const std::string& version) {
    const auto bundle = parent / (name + ".app");
    writeFile(bundle / "Contents" / "Info.plist",
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><dict>"
              "<key>CFBundleIdentifier</key><string>" + identifier + "</string>"
              "<key>CFBundleExecutable</key><string>" + name + "</string>"
              "<key>CFBundleName</key><string>" + name + "</string>"
              "<key>CFBundleShortVersionString</key><string>" + version + "</string>"
              "<key>CFBundleIconFile</key><string>AppIcon</string>"
              "</dict></plist>\n");
    writeFile(bundle / "Contents" / "MacOS" / name, "not really mach-o");
    writeBytes(bundle / "Contents" / "Resources" / "AppIcon.icns", fakeIcns());
    // Real bundles (Xcode) nest frameworks beyond MAX_PATH; walks, sizes and
    // removal must reach them.
    auto deep = bundle / "Contents" / "Frameworks";
    for (int level = 0; level < 12; ++level)
        deep /= "VeryLongFrameworkDirectoryName" + std::to_string(level);
    writeFile(deep / "payload.bin", std::string(1000, 'p'));
    // A nested helper app must not be installed as a second application.
    writeFile(bundle / "Contents" / "Helpers" / "Helper.app" / "Contents" / "Info.plist", "<plist/>");
    return bundle;
}

}  // namespace

int main() {
    const auto root = fs::temp_directory_path() /
                      ("mosaic-installer-test-" + std::to_string(std::rand()) + "-" +
                       std::to_string(static_cast<long long>(fs::file_time_type::clock::now().time_since_epoch().count())));
    fs::create_directories(root);

    // Identifier validation guards file names and registry keys.
    check(ApplicationLibrary::validBundleIdentifier("com.apple.dt.Xcode"), "valid identifier");
    check(!ApplicationLibrary::validBundleIdentifier("../evil"), "traversal identifier rejected");
    check(!ApplicationLibrary::validBundleIdentifier("a\\b"), "separator identifier rejected");
    check(!ApplicationLibrary::validBundleIdentifier(""), "empty identifier rejected");

    // Receipts round-trip, including escaped values.
    InstallReceipt receipt;
    receipt.bundleIdentifier = "dev.mosaic.Test";
    receipt.displayName = "Line\\One\nTwo";
    receipt.version = "1.2";
    receipt.bundlePath = root / "Applications" / "Test.app";
    receipt.sourceFormat = PackageFormat::AppleXip;
    receipt.installedBytes = 42;
    InstallReceipt parsed;
    check(static_cast<bool>(ApplicationLibrary::parseReceipt(ApplicationLibrary::serializeReceipt(receipt), parsed)),
          "receipt parses");
    check(parsed.displayName == receipt.displayName, "receipt display name round-trips");
    check(parsed.bundlePath == receipt.bundlePath, "receipt path round-trips");
    check(parsed.sourceFormat == PackageFormat::AppleXip && parsed.installedBytes == 42,
          "receipt metadata round-trips");
    check(!ApplicationLibrary::parseReceipt("format=other\n", parsed), "foreign receipt rejected");

    // Icon conversion selects the 256px PNG and writes a PNG-backed ICO.
    const auto icns = root / "icon.icns";
    writeBytes(icns, fakeIcns());
    const auto ico = root / "icon.ico";
    check(static_cast<bool>(convertIcnsToIco(icns, ico)), "icns converts");
    {
        std::ifstream stream(ico, std::ios::binary);
        std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
        check(bytes.size() > 22 && bytes[2] == 1 && bytes[4] == 1, "ico header");
        check(bytes.size() > 22 && bytes[6] == 0, "ico uses the 256px representation");
        check(bytes.size() > 30 && bytes[22] == 0x89 && bytes[23] == 'P', "ico embeds PNG");
    }

    // Unknown content is refused before any extraction.
    writeFile(root / "random.dmg", std::string(4096, 'x'));
    PackageFormat format{};
    check(!detectPackageFormat(root / "random.dmg", format), "garbage .dmg rejected");

    // End-to-end with a bare bundle: install, list, reinstall, uninstall.
    const auto source = makeBundle(root / "source", "Sample", "dev.mosaic.Sample", "1.0");
    check(static_cast<bool>(detectPackageFormat(source, format)) && format == PackageFormat::AppleBundle,
          "bundle detected");
    check(findApplicationBundles(root / "source").size() == 1, "nested helper apps are skipped");

    const ApplicationLibrary library(root / "library");
    std::vector<InstallReceipt> installed;
    auto status = library.install(source, {}, installed);
    if (!status) std::cerr << status.message << "\n";
    check(static_cast<bool>(status) && installed.size() == 1, "bundle installs");
    if (installed.size() == 1) {
        check(fs::is_regular_file(installed[0].bundlePath / "Contents" / "MacOS" / "Sample"),
              "bundle published into Applications");
        check(installed[0].bundlePath.parent_path() == library.applicationsDirectory(),
              "bundle lives in the library");
        check(fs::is_regular_file(installed[0].iconPath), "icon generated");
        check(installed[0].version == "1.0", "version recorded");
        check(installed[0].installedBytes >= 1000 + 17, "size includes paths beyond MAX_PATH");
    }
    check(fs::is_directory(source), "source bundle untouched");
    check(fs::is_empty(library.stagingDirectory()), "staging cleaned");

    makeBundle(root / "source2", "Sample", "dev.mosaic.Sample", "2.0");
    status = library.install(root / "source2" / "Sample.app", {}, installed);
    check(static_cast<bool>(status) && installed.size() == 1 && installed[0].version == "2.0",
          "reinstall replaces previous version");
    std::vector<InstallReceipt> listed;
    check(static_cast<bool>(library.list(listed)) && listed.size() == 1, "one receipt after upgrade");

    InstallReceipt removed;
    check(static_cast<bool>(library.uninstall("dev.mosaic.Sample", removed)), "uninstall succeeds");
    check(!fs::exists(removed.bundlePath), "bundle removed");
    check(!fs::exists(library.applicationsDirectory() / "Sample.app"), "deep bundle fully removed");
    check(!library.find("dev.mosaic.Sample", removed), "receipt removed");

    // A tampered receipt must not delete outside the library.
    const auto outside = makeBundle(root / "outside", "Victim", "dev.mosaic.Victim", "1.0");
    InstallReceipt forged;
    forged.bundleIdentifier = "dev.mosaic.Victim";
    forged.displayName = "Victim";
    forged.bundlePath = outside;
    fs::create_directories(library.receiptsDirectory());
    writeFile(library.receiptsDirectory() / "dev.mosaic.Victim.receipt",
              ApplicationLibrary::serializeReceipt(forged));
    check(!library.uninstall("dev.mosaic.Victim", removed), "forged receipt refused");
    check(fs::is_directory(outside), "outside bundle preserved");

    std::error_code error;
    fs::remove_all(root, error);
    if (failures == 0) std::cout << "application installer contracts passed\n";
    return failures == 0 ? 0 : 1;
}
