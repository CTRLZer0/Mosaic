// Mosaic — Win32 PackageKit private-framework compatibility provider.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32PackageKitProvider.h"

#if defined(_WIN32)

#include <array>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <mosaic/exec/AArch64GuestExecutor.h>
#include <mosaic/objc/RuntimeBridge.h>
#include <mosaic/objc/WindowsHostRuntime.h>

#include "Win32FoundationRuntime.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

enum class PackageKind : size_t {
    BundleComponentVersion = 0,
    InstallClient,
    InstallRequest,
    Package,
    PackageSpecifier,
};

constexpr std::array<std::string_view, 5> kClassNames{
    "PKBundleComponentVersion",
    "PKInstallClient",
    "PKInstallRequest",
    "PKPackage",
    "PKPackageSpecifier",
};

struct State {
    std::mutex mutex;
    std::array<void*, kClassNames.size()> classes{};
    bool classesReady = false;
    uint64_t installErrorDomain = 0;
    std::unordered_map<uint64_t, PackageKind> objects;
    // PKPackage retains the NSURL passed at init; PKPackageSpecifier retains
    // its package reference.
    std::unordered_map<uint64_t, uint64_t> references;
};

State& state() {
    static State value;
    return value;
}

std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

core::Status ensureRuntime() {
    auto& value = state();
    {
        std::lock_guard lock(value.mutex);
        if (value.classesReady && value.installErrorDomain != 0) {
            return core::Status::ok();
        }
    }
    void* objectClass = nullptr;
    auto status = objc::ensureWindowsHostClass("NSObject", {}, objectClass);
    if (!status) return status;
    for (size_t index = 0; index < kClassNames.size(); ++index) {
        void* cls = nullptr;
        status = objc::ensureWindowsHostClass(
            std::string(kClassNames[index]), "NSObject", cls);
        if (!status) return status;
        if (cls == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 did not create PackageKit class");
        }
        std::lock_guard lock(value.mutex);
        value.classes[index] = cls;
    }
    const uint64_t domain = win32FoundationStringConstant("PKInstallErrorDomain");
    if (domain == 0) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "PackageKit error-domain allocation failed");
    }
    std::lock_guard lock(value.mutex);
    value.installErrorDomain = domain;
    value.classesReady = true;
    return core::Status::ok();
}

uint64_t classToken(PackageKind kind) {
    return reinterpret_cast<uint64_t>(state().classes[static_cast<size_t>(kind)]);
}

uint64_t createObject(PackageKind kind, uint64_t reference) {
    void* object = objc::createWindowsHostObject(state().classes[static_cast<size_t>(kind)]);
    const uint64_t token = reinterpret_cast<uint64_t>(object);
    if (token == 0) return 0;
    std::lock_guard lock(state().mutex);
    state().objects.emplace(token, kind);
    if (reference != 0) state().references.emplace(token, reference);
    return token;
}

void writeNullPointer(exec::AArch64GuestServiceCallFrame& frame, uint64_t address) {
    if (address == 0) return;
    if (auto* out = writableGuestBytes(frame, address, sizeof(uint64_t));
        out != nullptr) {
        const uint64_t nullValue = 0;
        std::memcpy(out, &nullValue, sizeof(nullValue));
    }
}

uint64_t referenceFor(uint64_t object) {
    std::lock_guard lock(state().mutex);
    const auto found = state().references.find(object);
    return found == state().references.end() ? 0 : found->second;
}

core::Status dispatchClassMessage(
    exec::AArch64GuestServiceCallFrame& frame, PackageKind kind,
    std::string_view selector, bool& handled) {
    handled = true;
    if (kind == PackageKind::Package) {
        if (selector == "packageWithURL:" || selector == "packageWithURL:options:") {
            frame.generalPurpose[0] = createObject(
                PackageKind::Package, frame.generalPurpose[2]);
            return core::Status::ok();
        }
    }
    if (kind == PackageKind::InstallRequest) {
        if (selector == "requestWithPackages:destination:") {
            frame.generalPurpose[0] =
                createObject(PackageKind::InstallRequest, frame.generalPurpose[2]);
            return core::Status::ok();
        }
    }
    // Unknown model constructors yield nil; PackageKit cannot serve them here.
    frame.generalPurpose[0] = 0;
    return core::Status::ok();
}

core::Status dispatchObjectMessage(
    exec::AArch64GuestServiceCallFrame& frame, PackageKind kind,
    std::string_view selector, bool& handled) {
    handled = true;
    switch (kind) {
        case PackageKind::Package:
            if (selector == "initWithURL:" || selector == "initWithURL:options:") {
                {
                    std::lock_guard lock(state().mutex);
                    state().references[frame.generalPurpose[0]] =
                        frame.generalPurpose[2];
                }
                return core::Status::ok();
            }
            if (selector == "fileURL") {
                frame.generalPurpose[0] = referenceFor(frame.generalPurpose[0]);
                return core::Status::ok();
            }
            if (selector == "packageVersion" || selector == "version") {
                frame.generalPurpose[0] =
                    win32FoundationStringConstant("0");
                return core::Status::ok();
            }
            break;
        case PackageKind::PackageSpecifier:
            if (selector == "initWithPackage:") {
                {
                    std::lock_guard lock(state().mutex);
                    state().references[frame.generalPurpose[0]] =
                        frame.generalPurpose[2];
                }
                return core::Status::ok();
            }
            if (selector == "package") {
                frame.generalPurpose[0] = referenceFor(frame.generalPurpose[0]);
                return core::Status::ok();
            }
            if (selector == "displayName") {
                frame.generalPurpose[0] =
                    win32FoundationStringConstant("Package");
                return core::Status::ok();
            }
            break;
        case PackageKind::InstallRequest:
            if (selector == "performPreflightCheckReturningError:") {
                writeNullPointer(frame, frame.generalPurpose[2]);
                frame.generalPurpose[0] = 1;
                return core::Status::ok();
            }
            if (selector == "totalSizeRequired" || selector == "installSize") {
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }
            if (selector == "packages") {
                frame.generalPurpose[0] = win32FoundationEmptyArray();
                return core::Status::ok();
            }
            break;
        case PackageKind::InstallClient:
            if (selector ==
                "initWithRequest:delegate:options:error:") {
                writeNullPointer(frame, frame.generalPurpose[5]);
                return core::Status::ok();
            }
            if (selector == "request" || selector == "delegate") {
                frame.generalPurpose[0] =
                    selector == "request" ? frame.generalPurpose[2] : 0;
                return core::Status::ok();
            }
            break;
        case PackageKind::BundleComponentVersion:
            break;
    }
    // Every other message on a PackageKit model object has no Windows
    // equivalent. Returning nil is the "nothing installed / not supported"
    // contract documented for this provider.
    frame.generalPurpose[0] = 0;
    return core::Status::ok();
}

}  // namespace

bool isWin32PackageKitInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos
        ? installName : installName.substr(slash + 1);
    return base == "PackageKit" || base == "MPK";
}

core::Status resolveWin32PackageKitProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    handled = true;
    guestAddress = 0;
    auto status = ensureRuntime();
    if (!status) return status;
    const auto symbol = bareSymbol(symbolName);
    constexpr std::string_view kClassPrefix = "OBJC_CLASS_$_";
    constexpr std::string_view kMetaClassPrefix = "OBJC_METACLASS_$_";
    bool metaclass = false;
    std::string_view className;
    if (symbol.starts_with(kClassPrefix)) {
        className = symbol.substr(kClassPrefix.size());
    } else if (symbol.starts_with(kMetaClassPrefix)) {
        className = symbol.substr(kMetaClassPrefix.size());
        metaclass = true;
    } else if (symbol == "PKInstallErrorDomain") {
        guestAddress = reinterpret_cast<uint64_t>(&state().installErrorDomain);
        return core::Status::ok();
    } else {
        handled = false;
        return core::Status::ok();
    }
    for (size_t index = 0; index < kClassNames.size(); ++index) {
        if (className != kClassNames[index]) continue;
        guestAddress = metaclass
            ? reinterpret_cast<uint64_t>(objc::nativeMetaClass(className))
            : classToken(static_cast<PackageKind>(index));
        if (metaclass && guestAddress == 0) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "libobjc2 did not expose PackageKit metaclass");
        }
        return core::Status::ok();
    }
    handled = false;
    return core::Status::ok();
}

core::Status bindWin32PackageKitProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    (void)bridge;
    // PackageKit's audited surface is classes plus one error-domain string;
    // there are no C entry points to bind.
    return resolveWin32PackageKitProviderSymbol(
        symbolName, guestAddress, handled);
}

core::Status dispatchWin32PackageKitMessage(
    exec::AArch64GuestServiceCallFrame& frame, bool& handled) {
    handled = false;
    auto status = ensureRuntime();
    if (!status) return status;
    const uint64_t receiver = frame.generalPurpose[0];
    const std::string_view selector =
        objc::selectorName(frame.generalPurpose[1]);
    for (size_t index = 0; index < kClassNames.size(); ++index) {
        if (receiver != reinterpret_cast<uint64_t>(state().classes[index])) continue;
        handled = true;
        return dispatchClassMessage(
            frame, static_cast<PackageKind>(index), selector, handled);
    }
    PackageKind kind = PackageKind::BundleComponentVersion;
    {
        std::lock_guard lock(state().mutex);
        const auto found = state().objects.find(receiver);
        if (found == state().objects.end()) return core::Status::ok();
        kind = found->second;
    }
    handled = true;
    return dispatchObjectMessage(frame, kind, selector, handled);
}

}  // namespace mosaic::runtime::detail

#endif
