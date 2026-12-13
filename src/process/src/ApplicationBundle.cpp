/*
 * Mosaic — Apple application bundle inspection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: validates Apple application bundles and resolves their main executable.
 * Changelog:
 * - 2026-08-31: parse minimum system version into shared application metadata.
 * - 2026-08-31: distinguish macOS Contents bundles from root-layout iOS/iPadOS bundles.
 */
#include <mosaic/process/ApplicationBundle.h>

#include <mosaic/core/PropertyList.h>

#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace mosaic::process {

namespace {

#if defined(__APPLE__)
template <typename T>
struct CFReleaser {
    void operator()(T value) const {
        if (value != nullptr) {
            CFRelease(value);
        }
    }
};

template <typename T>
using CFPointer = std::unique_ptr<std::remove_pointer_t<T>, CFReleaser<T>>;

std::string stringValue(CFDictionaryRef dictionary, CFStringRef key) {
    const auto value = static_cast<CFStringRef>(CFDictionaryGetValue(dictionary, key));
    if (value == nullptr || CFGetTypeID(value) != CFStringGetTypeID()) {
        return {};
    }
    const CFIndex length = CFStringGetLength(value);
    const CFIndex capacity = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
    if (capacity <= 0) {
        return {};
    }
    std::vector<char> buffer(static_cast<size_t>(capacity));
    if (!CFStringGetCString(value, buffer.data(), capacity, kCFStringEncodingUTF8)) {
        return {};
    }
    return buffer.data();
}
#endif

core::Status readFile(const std::filesystem::path& path, std::vector<uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "unable to open bundle property list: " + path.string());
    }
    const auto end = stream.tellg();
    if (end < 0 || static_cast<uint64_t>(end) > std::numeric_limits<size_t>::max()) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "unable to determine property list size");
    }
    bytes.resize(static_cast<size_t>(end));
    stream.seekg(0);
    if (!bytes.empty() && !stream.read(reinterpret_cast<char*>(bytes.data()), bytes.size())) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "unable to read complete property list");
    }
    return core::Status::ok();
}

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool isWithin(const std::filesystem::path& parent, const std::filesystem::path& child) {
    const auto [parentEnd, childEnd] =
        std::mismatch(parent.begin(), parent.end(), child.begin(), child.end());
    (void)childEnd;
    return parentEnd == parent.end();
}

[[maybe_unused]] std::string xmlPlistString(std::string_view plist, std::string_view key) {
    const std::string needle = "<key>" + std::string(key) + "</key>";
    const auto keyOffset = plist.find(needle);
    if (keyOffset == std::string_view::npos) return {};
    const auto afterKey = plist.substr(keyOffset + needle.size());
    const auto stringTag = afterKey.find("<string>");
    if (stringTag == std::string_view::npos) return {};
    const auto valueStart = afterKey.substr(stringTag + 8);
    const auto valueEnd = valueStart.find("</string>");
    if (valueEnd == std::string_view::npos) return {};
    return std::string(valueStart.substr(0, valueEnd));
}

core::Status parseInfoPlist(const std::vector<uint8_t>& bytes,
                            ApplicationBundleLayout layout,
                            ApplicationInfo& parsed) {
    if (bytes.size() >= 8 &&
        std::string_view(reinterpret_cast<const char*>(bytes.data()), 8) == "bplist00") {
        core::PropertyListValue root;
        auto status = core::parseBinaryPropertyList(bytes, root);
        if (!status) return status;
        const auto* dictionary = root.dictionary();
        if (!dictionary) return invalid("Info.plist is not a property-list dictionary");
        parsed.bundleIdentifier = core::propertyListString(*dictionary, "CFBundleIdentifier");
        parsed.executableName = core::propertyListString(*dictionary, "CFBundleExecutable");
        parsed.displayName = core::propertyListString(*dictionary, "CFBundleDisplayName");
        if (parsed.displayName.empty())
            parsed.displayName = core::propertyListString(*dictionary, "CFBundleName");
        parsed.version = core::propertyListString(*dictionary, "CFBundleShortVersionString");
        parsed.iconFile = core::propertyListString(*dictionary, "CFBundleIconFile");
        parsed.minimumSystemVersion = core::propertyListString(
            *dictionary, layout == ApplicationBundleLayout::AppleMobileRoot
                ? "MinimumOSVersion" : "LSMinimumSystemVersion");
        if (layout == ApplicationBundleLayout::AppleMobileRoot)
            parsed.mainStoryboardName = core::propertyListString(*dictionary, "UIMainStoryboardFile");
        parsed.layout = layout;
        return core::Status::ok();
    }
    const std::string_view plist(reinterpret_cast<const char*>(bytes.data()), bytes.size());

#if defined(__APPLE__)
    CFPointer<CFDataRef> data(CFDataCreate(kCFAllocatorDefault, bytes.data(),
                                           static_cast<CFIndex>(bytes.size())));
    if (!data) {
        return invalid("unable to allocate property list data");
    }
    CFErrorRef propertyListError = nullptr;
    CFPointer<CFPropertyListRef> propertyList(CFPropertyListCreateWithData(
        kCFAllocatorDefault, data.get(), kCFPropertyListImmutable, nullptr, &propertyListError));
    CFPointer<CFErrorRef> retainedError(propertyListError);
    if (!propertyList || CFGetTypeID(propertyList.get()) != CFDictionaryGetTypeID()) {
        return invalid("Info.plist is not a valid property list dictionary");
    }
    const auto dictionary = static_cast<CFDictionaryRef>(propertyList.get());
    parsed.bundleIdentifier = stringValue(dictionary, CFSTR("CFBundleIdentifier"));
    parsed.executableName = stringValue(dictionary, CFSTR("CFBundleExecutable"));
    parsed.displayName = stringValue(dictionary, CFSTR("CFBundleDisplayName"));
    if (parsed.displayName.empty()) {
        parsed.displayName = stringValue(dictionary, CFSTR("CFBundleName"));
    }
    parsed.version = stringValue(dictionary, CFSTR("CFBundleShortVersionString"));
    parsed.iconFile = stringValue(dictionary, CFSTR("CFBundleIconFile"));
    parsed.minimumSystemVersion = layout == ApplicationBundleLayout::AppleMobileRoot
        ? stringValue(dictionary, CFSTR("MinimumOSVersion"))
        : stringValue(dictionary, CFSTR("LSMinimumSystemVersion"));
    if (layout == ApplicationBundleLayout::AppleMobileRoot)
        parsed.mainStoryboardName = stringValue(dictionary, CFSTR("UIMainStoryboardFile"));
#else
    parsed.bundleIdentifier = xmlPlistString(plist, "CFBundleIdentifier");
    parsed.executableName = xmlPlistString(plist, "CFBundleExecutable");
    parsed.displayName = xmlPlistString(plist, "CFBundleDisplayName");
    if (parsed.displayName.empty()) {
        parsed.displayName = xmlPlistString(plist, "CFBundleName");
    }
    parsed.version = xmlPlistString(plist, "CFBundleShortVersionString");
    parsed.iconFile = xmlPlistString(plist, "CFBundleIconFile");
    parsed.minimumSystemVersion = xmlPlistString(
        plist, layout == ApplicationBundleLayout::AppleMobileRoot
            ? "MinimumOSVersion" : "LSMinimumSystemVersion");
    if (layout == ApplicationBundleLayout::AppleMobileRoot)
        parsed.mainStoryboardName = xmlPlistString(plist, "UIMainStoryboardFile");
#endif
    parsed.layout = layout;
    (void)plist;
    return core::Status::ok();
}

}  // namespace

core::Status ApplicationBundle::inspect(const std::string& bundlePath, ApplicationInfo& out) const {
    const std::filesystem::path bundle(bundlePath);
    std::error_code error;
    if (!std::filesystem::is_directory(bundle, error)) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "application bundle directory not found: " + bundlePath);
    }

    auto infoPlist = bundle / "Contents" / "Info.plist";
    auto executableDirectory = bundle / "Contents" / "MacOS";
    ApplicationBundleLayout layout = ApplicationBundleLayout::MacOSContents;
    if (!std::filesystem::is_regular_file(infoPlist, error)) {
        infoPlist = bundle / "Info.plist";
        executableDirectory = bundle;
        layout = ApplicationBundleLayout::AppleMobileRoot;
    }
    if (!std::filesystem::is_regular_file(infoPlist, error)) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "bundle has no Info.plist: " + bundlePath);
    }

    std::vector<uint8_t> bytes;
    auto status = readFile(infoPlist, bytes);
    if (!status) {
        return status;
    }

    ApplicationInfo parsed;
    parsed.bundlePath = std::filesystem::absolute(bundle).lexically_normal().string();
    parsed.infoPlistPath = std::filesystem::absolute(infoPlist).lexically_normal().string();
    status = parseInfoPlist(bytes, layout, parsed);
    if (!status) {
        return status;
    }
    if (parsed.displayName.empty()) {
        parsed.displayName = bundle.stem().string();
    }
    parsed.layout = layout;

    if (parsed.bundleIdentifier.empty()) {
        return invalid("Info.plist is missing CFBundleIdentifier");
    }
    if (parsed.executableName.empty()) {
        return invalid("Info.plist is missing CFBundleExecutable");
    }
    const std::filesystem::path executableName(parsed.executableName);
    if (executableName.is_absolute() || executableName.filename() != executableName) {
        return invalid("CFBundleExecutable must be a file name without path components");
    }
    const auto executable = executableDirectory / executableName;
    if (!std::filesystem::is_regular_file(executable, error)) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "bundle executable not found: " + executable.string());
    }
    const auto canonicalBundle = std::filesystem::weakly_canonical(bundle, error);
    if (error) {
        return invalid("unable to canonicalize application bundle path");
    }
    const auto canonicalExecutable = std::filesystem::weakly_canonical(executable, error);
    if (error || !isWithin(canonicalBundle, canonicalExecutable)) {
        return invalid("bundle executable resolves outside the application bundle");
    }
    parsed.executablePath = canonicalExecutable.string();
    out = parsed;
    return core::Status::ok();
}

}  // namespace mosaic::process
