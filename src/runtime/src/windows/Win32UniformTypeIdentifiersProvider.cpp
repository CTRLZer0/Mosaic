// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32UniformTypeIdentifiersProvider.h"

#if defined(_WIN32)

#include <algorithm>
#include <cctype>
#include <mutex>
#include <string>
#include <unordered_map>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32FoundationRuntime.h"

namespace mosaic::runtime::detail {
namespace {

struct TypePayload {
    std::string identifier;
    std::string extension;
    bool bundle = false;
};

struct State {
    struct ExportSlots {
        uint64_t bundleObject = 0;
        uint64_t tiffObject = 0;
        uint64_t rtfObject = 0;
    } exports;
    std::mutex mutex;
    void* typeClass = nullptr;
    std::unordered_map<uint64_t, TypePayload> objects;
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
    if (value.typeClass != nullptr && value.exports.bundleObject != 0 &&
        value.exports.tiffObject != 0 && value.exports.rtfObject != 0)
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
    value.exports.bundleObject = reinterpret_cast<uint64_t>(bundle);
    void* tiff = objc::createWindowsHostObject(value.typeClass);
    value.exports.tiffObject = reinterpret_cast<uint64_t>(tiff);
    void* rtf = objc::createWindowsHostObject(value.typeClass);
    value.exports.rtfObject = reinterpret_cast<uint64_t>(rtf);
    if (value.exports.bundleObject == 0 || value.exports.tiffObject == 0 ||
        value.exports.rtfObject == 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "libobjc2 did not create exported UTType objects");
    }
    value.objects.emplace(value.exports.bundleObject,
                          TypePayload{"com.apple.bundle", {}, true});
    value.objects.emplace(value.exports.tiffObject,
                          TypePayload{"public.tiff", "tiff", false});
    value.objects.emplace(value.exports.rtfObject,
                          TypePayload{"public.rtf", "rtf", false});
    return core::Status::ok();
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
    return {reinterpret_cast<uint64_t>(&state().exports),
            sizeof(state().exports)};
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
        guestAddress = reinterpret_cast<uint64_t>(&state().exports.bundleObject);
        return core::Status::ok();
    }
    if (symbol == "UTTypeTIFF") {
        guestAddress = reinterpret_cast<uint64_t>(&state().exports.tiffObject);
        return core::Status::ok();
    }
    if (symbol == "UTTypeRTF") {
        guestAddress = reinterpret_cast<uint64_t>(&state().exports.rtfObject);
        return core::Status::ok();
    }
    handled = false;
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
