// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32UniformTypeIdentifiersProvider.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <cctype>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32FoundationRuntime.h"
#include "Win32ProviderBridge.h"

namespace mosaic::runtime::detail {
namespace {

struct TypePayload {
    std::string identifier;
    std::string extension;
    bool bundle = false;
};

struct State {
    std::array<uint64_t, 2048> exportSlots{};
    size_t nextExportSlot = 3;
    std::mutex mutex;
    void* typeClass = nullptr;
    std::unordered_map<uint64_t, TypePayload> objects;
    std::unordered_map<std::string, uint64_t> namedTypeObjects;
};
State& state() {
    static State value;
    return value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

std::string normalizedExtension(std::string value) {
    while (!value.empty() && value.front() == '.') value.erase(value.begin());
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

bool bundleExtension(std::string_view extension) {
    return extension == "app" || extension == "bundle" ||
           extension == "framework" || extension == "plugin" ||
           extension == "appex";
}

std::string identifierForExtension(std::string_view extension) {
    if (extension == "app") return "com.apple.application-bundle";
    if (extension == "bundle") return "com.apple.bundle";
    if (extension == "framework") return "com.apple.framework";
    if (extension == "plugin") return "com.apple.plugin";
    if (extension == "appex") return "com.apple.app-extension";
    return "dyn.ext." + std::string(extension);
}
core::Status ensureRuntime() {
    auto& value = state();
    if (value.typeClass != nullptr && value.exportSlots[0] != 0 &&
        value.exportSlots[1] != 0 && value.exportSlots[2] != 0)
        return core::Status::ok();

    void* objectClass = nullptr;
    auto status = objc::ensureWindowsHostClass(
        "NSObject", {}, objectClass);
    if (!status) return status;
    status = objc::ensureWindowsHostClass(
        "UTType", "NSObject", value.typeClass);
    if (!status) return status;
    if (value.typeClass == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 did not create UTType");
    }
    void* bundle = objc::createWindowsHostObject(value.typeClass);
    void* tiff = objc::createWindowsHostObject(value.typeClass);
    void* rtf = objc::createWindowsHostObject(value.typeClass);
    if (bundle == nullptr || tiff == nullptr || rtf == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 did not create exported UTType objects");
    }
    value.exportSlots[0] = reinterpret_cast<uint64_t>(bundle);
    value.exportSlots[1] = reinterpret_cast<uint64_t>(tiff);
    value.exportSlots[2] = reinterpret_cast<uint64_t>(rtf);
    value.objects.emplace(value.exportSlots[0],
                          TypePayload{"com.apple.bundle", {}, true});
    value.objects.emplace(value.exportSlots[1],
                          TypePayload{"public.tiff", "tiff", false});
    value.objects.emplace(value.exportSlots[2],
                          TypePayload{"public.rtf", "rtf", false});
    return core::Status::ok();
}

std::string identifierForTypeSymbol(std::string_view symbol) {
    // UniformTypeIdentifiers/UTCoreTypes.h documents each UTType identifier in
    // a "UTI:" comment immediately above its declaration.
    static constexpr std::pair<std::string_view, std::string_view>
        kTypeIdentifiers[] = {
            {"UTTypeItem", "public.item"},
            {"UTTypeContent", "public.content"},
            {"UTTypeCompositeContent", "public.composite-content"},
            {"UTTypeDiskImage", "public.disk-image"},
            {"UTTypeData", "public.data"},
            {"UTTypeDirectory", "public.directory"},
            {"UTTypeResolvable", "com.apple.resolvable"},
            {"UTTypeSymbolicLink", "public.symlink"},
            {"UTTypeExecutable", "public.executable"},
            {"UTTypeURLBookmarkData", "com.apple.bookmark"},
            {"UTTypeURL", "public.url"},
            {"UTTypeFileURL", "public.file-url"},
            {"UTTypeText", "public.text"},
            {"UTTypePlainText", "public.plain-text"},
            {"UTTypeUTF8PlainText", "public.utf8-plain-text"},
            {"UTTypeRTF", "public.rtf"},
            {"UTTypeHTML", "public.html"},
            {"UTTypeXML", "public.xml"},
            {"UTTypeYAML", "public.yaml"},
            {"UTTypeSourceCode", "public.source-code"},
            {"UTTypeCSource", "public.c-source"},
            {"UTTypeObjectiveCSource", "public.objective-c-source"},
            {"UTTypeSwiftSource", "public.swift-source"},
            {"UTTypeCPlusPlusSource", "public.c-plus-plus-source"},
            {"UTTypeObjectiveCPlusPlusSource",
             "public.objective-c-plus-plus-source"},
            {"UTTypeCHeader", "public.c-header"},
            {"UTTypeCPlusPlusHeader", "public.c-plus-plus-header"},
            {"UTTypePropertyList", "com.apple.property-list"},
            {"UTTypeXMLPropertyList", "com.apple.xml-property-list"},
            {"UTTypePDF", "com.adobe.pdf"},
            {"UTTypeRTFD", "com.apple.rtfd"},
            {"UTTypeWebArchive", "com.apple.webarchive"},
            {"UTTypeImage", "public.image"},
            {"UTTypeJPEG", "public.jpeg"},
            {"UTTypeTIFF", "public.tiff"},
            {"UTTypeGIF", "com.compuserve.gif"},
            {"UTTypePNG", "public.png"},
            {"UTTypeICNS", "com.apple.icns"},
            {"UTTypeFolder", "public.folder"},
            {"UTTypePackage", "com.apple.package"},
            {"UTTypeBundle", "com.apple.bundle"},
            {"UTTypePluginBundle", "com.apple.plugin"},
            {"UTTypeXPCService", "com.apple.xpc-service"},
            {"UTTypeFramework", "com.apple.framework"},
            {"UTTypeApplication", "com.apple.application"},
            {"UTTypeApplicationBundle", "com.apple.application-bundle"},
            {"UTTypeUnixExecutable", "public.unix-executable"},
            {"UTTypeArchive", "public.archive"},
            {"UTTypeGZIP", "org.gnu.gnu-zip-archive"},
            {"UTTypeZIP", "public.zip-archive"},
            {"UTTypeAudiovisualContent", "public.audiovisual-content"},
            {"UTTypeMovie", "public.movie"},
            {"UTTypeVideo", "public.video"},
            {"UTTypeAudio", "public.audio"},
            {"UTTypeQuickTimeMovie", "com.apple.quicktime-movie"},
            {"UTTypeMPEG4Movie", "public.mpeg-4"},
            {"UTTypeMPEG4Audio", "public.mpeg-4-audio"},
            {"UTTypeMP3", "public.mp3"},
            {"UTTypeJSON", "public.json"},
        };
    for (const auto& [name, identifier] : kTypeIdentifiers) {
        if (symbol == name) return std::string(identifier);
    }
    std::string identifier(symbol);
    if (identifier.starts_with("UTType")) identifier.erase(0, 6);
    std::transform(identifier.begin(), identifier.end(), identifier.begin(),
                   [](unsigned char ch) {
                       return static_cast<char>(std::tolower(ch));
                   });
    return "public." + identifier;
}

uint64_t createType(std::string extension) {
    if (!ensureRuntime()) return 0;
    extension = normalizedExtension(std::move(extension));
    if (extension.empty()) return 0;
    void* object = objc::createWindowsHostObject(state().typeClass);
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, TypePayload{
        identifierForExtension(extension), extension,
        bundleExtension(extension)});
    return token;
}
core::Status dispatchClassMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "typeWithFilenameExtension:") {
        std::string extension;
        if (!win32FoundationStringValue(
                frame, frame.generalPurpose[2], extension)) {
            frame.generalPurpose[0] = 0;
            return core::Status::ok();
        }
        frame.generalPurpose[0] = createType(std::move(extension));
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status dispatchObjectMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    const TypePayload& payload,
    std::string_view selector, bool& handled) {
    handled = true;
    if (selector == "conformsToType:") {
        TypePayload other;
        bool found = false;
        {
            std::lock_guard lock(state().mutex);
            const auto it = state().objects.find(frame.generalPurpose[2]);
            if (it != state().objects.end()) {
                other = it->second;
                found = true;
            }
        }
        frame.generalPurpose[0] = found &&
            (payload.identifier == other.identifier ||
             (other.bundle && payload.bundle));
        return core::Status::ok();
    }
    if (selector == "identifier") {
        frame.generalPurpose[0] =
            win32FoundationStringConstant(payload.identifier);
        return core::Status::ok();
    }
    if (selector == "preferredFilenameExtension") {
        frame.generalPurpose[0] = payload.extension.empty() ? 0 :
            win32FoundationStringConstant(payload.extension);
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

}  // namespace

bool isWin32UniformTypeIdentifiersInstallName(
    std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "UniformTypeIdentifiers";
}

Win32UniformTypeIdentifiersRuntimeData
win32UniformTypeIdentifiersRuntimeData() noexcept {
    if (!ensureRuntime()) return {};
    return {reinterpret_cast<uint64_t>(state().exportSlots.data()),
            state().exportSlots.size() * sizeof(uint64_t)};
}
core::Status resolveWin32UniformTypeIdentifiersSymbol(
    std::string_view symbolName, uint64_t& guestAddress,
    bool& handled) {
    handled = true;
    guestAddress = 0;
    auto status = ensureRuntime();
    if (!status) return status;
    const auto symbol = bareSymbol(symbolName);
    if (symbol == "OBJC_CLASS_$_UTType") {
        guestAddress = reinterpret_cast<uint64_t>(state().typeClass);
        return core::Status::ok();
    }
    if (symbol == "OBJC_METACLASS_$_UTType") {
        guestAddress = reinterpret_cast<uint64_t>(
            objc::nativeMetaClass("UTType"));
        return core::Status::ok();
    }
    if (symbol == "UTTypeBundle") {
        guestAddress = reinterpret_cast<uint64_t>(&state().exportSlots[0]);
        return core::Status::ok();
    }
    if (symbol == "UTTypeTIFF") {
        guestAddress = reinterpret_cast<uint64_t>(&state().exportSlots[1]);
        return core::Status::ok();
    }
    if (symbol == "UTTypeRTF") {
        guestAddress = reinterpret_cast<uint64_t>(&state().exportSlots[2]);
        return core::Status::ok();
    }
    // Private exported constants in UniformTypeIdentifiers.tbd have no public
    // SDK header value. Keep them linkable with a fail-closed NULL data slot
    // instead of guessing their identifiers or tag-class string.
    if (symbol == "_UTTypeDevice" ||
        symbol == "_UTTagClassDeviceModelCode") {
        std::lock_guard lock(state().mutex);
        const std::string key(symbol);
        if (const auto found = state().namedTypeObjects.find(key);
            found != state().namedTypeObjects.end()) {
            guestAddress = found->second;
            return core::Status::ok();
        }
        if (state().nextExportSlot >= state().exportSlots.size()) {
            return core::Status::error(
                core::StatusCode::ResourceExhausted,
                "UniformTypeIdentifiers data arena is full");
        }
        const size_t slot = state().nextExportSlot++;
        state().exportSlots[slot] = 0;
        guestAddress = reinterpret_cast<uint64_t>(&state().exportSlots[slot]);
        state().namedTypeObjects.emplace(key, guestAddress);
        return core::Status::ok();
    }
    if (symbol.starts_with("UTType") || symbol.starts_with("UTTagClass")) {
        std::lock_guard lock(state().mutex);
        const std::string key(symbol);
        if (const auto found = state().namedTypeObjects.find(key);
            found != state().namedTypeObjects.end()) {
            guestAddress = found->second;
            return core::Status::ok();
        }
        if (state().nextExportSlot >= state().exportSlots.size()) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "UniformTypeIdentifiers data arena is full");
        }
        uint64_t value = 0;
        if (symbol == "UTTagClassFilenameExtension") {
            value = win32FoundationStringConstant("public.filename-extension");
        } else if (symbol == "UTTagClassMIMEType") {
            value = win32FoundationStringConstant("public.mime-type");
        } else {
            void* object = objc::createWindowsHostObject(state().typeClass);
            value = reinterpret_cast<uint64_t>(object);
            if (value != 0) {
                std::string identifier = identifierForTypeSymbol(symbol);
                std::string extension;
                const auto dot = identifier.rfind('.');
                if (dot != std::string::npos) extension = identifier.substr(dot + 1);
                state().objects.emplace(value, TypePayload{
                    std::move(identifier), std::move(extension), false});
            }
        }
        if (value == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "UTType object allocation failed");
        }
        const size_t slot = state().nextExportSlot++;
        state().exportSlots[slot] = value;
        guestAddress = reinterpret_cast<uint64_t>(&state().exportSlots[slot]);
        state().namedTypeObjects.emplace(key, guestAddress);
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status bindWin32UniformTypeIdentifiersSymbol(
    std::string_view symbolName,
    exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress,
    bool& handled) {
    auto status = resolveWin32UniformTypeIdentifiersSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;
    const auto symbol = bareSymbol(symbolName);
    if (symbol.starts_with("_UT")) {
        handled = true;
        return bindWin32ProviderCall(
            "UniformTypeIdentifiers", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            },
            guestAddress);
    }
    return core::Status::ok();
}

core::Status dispatchWin32UniformTypeIdentifiersMessage(
    exec::AArch64GuestServiceCallFrame& frame,
    bool& handled) {
    handled = false;
    auto status = ensureRuntime();
    if (!status) return status;
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector =
        objc::selectorName(frame.generalPurpose[1]);
    if (receiver == reinterpret_cast<uint64_t>(state().typeClass)) {
        return dispatchClassMessage(frame, selector, handled);
    }

    TypePayload payload;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(receiver);
        if (found == state().objects.end()) return core::Status::ok();
        payload = found->second;
    }
    return dispatchObjectMessage(frame, payload, selector, handled);
}

}  // namespace mosaic::runtime::detail

#endif
