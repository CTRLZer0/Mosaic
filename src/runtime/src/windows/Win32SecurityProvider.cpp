// Mosaic ? typed Security.framework semantics for translated Darwin guests on Win32.
// SPDX-License-Identifier: AGPL-3.0-only
#include "Win32SecurityProvider.h"

#if defined(_WIN32)

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <unordered_map>
#include <utility>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/loader/CodeSignature.h>
#include <mosaic/loader/MachOLoader.h>

#include "Win32CoreFoundationRuntime.h"
#include "Win32ProviderBridge.h"
#include "Win32ProviderMemory.h"

namespace mosaic::runtime::detail {
namespace {

constexpr int32_t kErrSecParam = -50;
constexpr int32_t kErrSecItemNotFound = -25300;
constexpr int32_t kErrAuthorizationDenied = -60005;
constexpr int32_t kErrAuthorizationInvalidRef = -60002;

constexpr std::array<std::pair<std::string_view, std::string_view>, 11> kKeychainConstants{{
    {"kSecAttrAccount", "acct"},
    {"kSecAttrProtocol", "ptcl"},
    {"kSecAttrProtocolFTPProxy", "ftpx"},
    {"kSecAttrProtocolHTTPProxy", "htpx"},
    {"kSecAttrProtocolHTTPSProxy", "htsx"},
    {"kSecAttrServer", "srvr"},
    {"kSecClass", "class"},
    {"kSecClassInternetPassword", "inet"},
    {"kSecReturnAttributes", "r_Attributes"},
    {"kSecReturnData", "r_Data"},
    {"kSecValueData", "v_Data"},
}};
constexpr int32_t kErrSecCSInvalidObjectRef = -67071;
constexpr int32_t kErrSecCSObjectRequired = -67069;
constexpr int32_t kErrSecCSStaticCodeNotFound = -67068;
constexpr int32_t kErrSecCSUnsigned = -67062;
constexpr int32_t kErrSecCSSignatureFailed = -67061;
constexpr int32_t kErrSecCSSignatureNotVerifiable = -67060;
constexpr int32_t kErrSecCSSignatureUnsupported = -67059;
constexpr int32_t kErrSecCSReqUnsupported = -67051;
constexpr int32_t kErrSecCSReqFailed = -67050;
constexpr int32_t kErrSecCSBadObjectFormat = -67049;

struct Requirement { std::string expression; };
struct StaticCode { std::string path; };
struct State {
    std::once_flag constantsOnce;
    std::array<uint64_t, 256> constantSlots{};
    std::unordered_map<std::string, size_t> dynamicConstantSlots;
    size_t nextConstantSlot = kKeychainConstants.size();
    bool constantsReady = false;
    std::mutex mutex;
    std::unordered_map<uint64_t, std::unique_ptr<Requirement>> requirements;
    std::unordered_map<uint64_t, std::unique_ptr<StaticCode>> staticCodes;
    // Opaque authorization handles. Windows has no Authorization Services
    // database, so the handle only proves the guest called AuthorizationCreate;
    // every rights query fails closed (see bindAuthorization).
    std::unordered_map<uint64_t, uint32_t> authorizations;
    uint64_t nextAuthorization = 0x415554480001ULL;
};

State& state() { static State value; return value; }
std::string_view bareSymbol(std::string_view symbol) {
    if (!symbol.empty() && symbol.front() == '_') symbol.remove_prefix(1);
    return symbol;
}

core::Status ensureConstants() {
    auto& value = state();
    std::call_once(value.constantsOnce, [&] {
        value.constantsReady = true;
        for (size_t index = 0; index < kKeychainConstants.size(); ++index) {
            value.constantSlots[index] = win32CoreFoundationCreateString(
                kKeychainConstants[index].second, true);
            value.constantsReady = value.constantsReady && value.constantSlots[index] != 0;
        }
    });
    return value.constantsReady ? core::Status::ok() :
        core::Status::error(core::StatusCode::ResourceExhausted,
                            "Security data-symbol allocation failed");
}

void setStatus(exec::AArch64GuestServiceCallFrame& frame, int32_t status) {
    frame.generalPurpose[0] = static_cast<uint64_t>(static_cast<int64_t>(status));
}

template <typename T>
uint64_t storeHandle(std::unordered_map<uint64_t, std::unique_ptr<T>>& objects,
                     std::unique_ptr<T> object) {
    const uint64_t token = reinterpret_cast<uint64_t>(object.get());
    objects.emplace(token, std::move(object));
    return token;
}

std::optional<std::string> entitlementExistsKey(std::string_view expression) {
    constexpr std::string_view prefix = "entitlement[\"";
    constexpr std::string_view suffix = "\"] exists";
    while (!expression.empty() && std::isspace(static_cast<unsigned char>(expression.front())))
        expression.remove_prefix(1);
    while (!expression.empty() && std::isspace(static_cast<unsigned char>(expression.back())))
        expression.remove_suffix(1);
    if (!expression.starts_with(prefix) || !expression.ends_with(suffix)) return std::nullopt;
    const auto key = expression.substr(prefix.size(), expression.size() - prefix.size() - suffix.size());
    if (key.empty() || !std::all_of(key.begin(), key.end(), [](unsigned char ch) {
            return std::isalnum(ch) || ch == '.' || ch == '-' || ch == '_';
        })) return std::nullopt;
    return std::string(key);
}

bool xmlEntitlementIsTrue(std::string_view xml, std::string_view key) {
    const std::string needle = "<key>" + std::string(key) + "</key>";
    const auto keyPos = xml.find(needle);
    if (keyPos == std::string_view::npos) return false;
    auto tail = xml.substr(keyPos + needle.size());
    while (!tail.empty() && std::isspace(static_cast<unsigned char>(tail.front())))
        tail.remove_prefix(1);
    return tail.starts_with("<true/>") || tail.starts_with("<true />");
}

int32_t signatureFailure(const core::Status& status,
                         const loader::ImageInfo* image = nullptr) {
    if (status.code == core::StatusCode::NotFound) return kErrSecCSStaticCodeNotFound;
    if (status.code == core::StatusCode::IntegrityFailure) return kErrSecCSSignatureFailed;
    if (status.code == core::StatusCode::Unsupported)
        return image != nullptr && !image->codeSignature.has_value()
            ? kErrSecCSUnsigned : kErrSecCSSignatureUnsupported;
    if (status.code == core::StatusCode::InvalidFormat) return kErrSecCSBadObjectFormat;
    return kErrSecCSSignatureNotVerifiable;
}

int32_t checkValidity(const StaticCode& code, const Requirement* requirement) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(code.path, ec)) return kErrSecCSStaticCodeNotFound;

    loader::MachOLoader loader;
    loader::ImageInfo image;
    auto status = loader.inspectImage(code.path, image);
    if (!status) return signatureFailure(status);

    loader::CodeSignatureVerifier verifier;
    loader::CodeSignatureInfo signature;
    status = verifier.verify(code.path, image, signature);
    if (!status) return signatureFailure(status, &image);
    if (!signature.codeSlotsValid) return kErrSecCSSignatureFailed;
    if (requirement == nullptr) return 0;

    const auto entitlement = entitlementExistsKey(requirement->expression);
    if (!entitlement.has_value()) return kErrSecCSReqUnsupported;
    return xmlEntitlementIsTrue(signature.entitlementsXml, *entitlement)
        ? 0 : kErrSecCSReqFailed;
}

core::Status bindItemCopyMatching(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    return bindWin32ProviderCall("Security", identity, bridge, [](auto& frame) {
        if (frame.generalPurpose[0] == 0) {
            setStatus(frame, kErrSecParam);
            return core::Status::ok();
        }
        if (frame.generalPurpose[1] != 0) {
            auto* resultOut = writableGuestBytes(
                frame, frame.generalPurpose[1], sizeof(uint64_t));
            if (resultOut == nullptr) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "SecItemCopyMatching result is unmapped");
            }
            const uint64_t nullResult = 0;
            std::memcpy(resultOut, &nullResult, sizeof(nullResult));
        }
        setStatus(frame, kErrSecItemNotFound);
        return core::Status::ok();
    }, guestAddress);
}
core::Status bindRequirementCreate(
    std::string_view identity, exec::AArch64HostCallBridge& bridge, uint64_t& guestAddress) {
    return bindWin32ProviderCall("Security", identity, bridge, [](auto& frame) {
        if (frame.generalPurpose[2] == 0) { setStatus(frame, kErrSecCSObjectRequired); return core::Status::ok(); }
        std::string expression;
        if (!win32CoreFoundationStringValue(frame, frame.generalPurpose[0], expression)) {
            setStatus(frame, kErrSecParam); return core::Status::ok();
        }
        auto* out = writableGuestBytes(frame, frame.generalPurpose[2], sizeof(uint64_t));
        if (out == nullptr) return core::Status::error(core::StatusCode::InvalidFormat,
                                                       "SecRequirementRef output is unmapped");
        auto object = std::make_unique<Requirement>();
        object->expression = std::move(expression);
        uint64_t token = 0;
        { std::lock_guard lock(state().mutex); token = storeHandle(state().requirements, std::move(object)); }
        std::memcpy(out, &token, sizeof(token));
        setStatus(frame, 0);
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindStaticCodeCreate(
    std::string_view identity, exec::AArch64HostCallBridge& bridge, uint64_t& guestAddress) {
    return bindWin32ProviderCall("Security", identity, bridge, [](auto& frame) {
        if (frame.generalPurpose[2] == 0) { setStatus(frame, kErrSecCSObjectRequired); return core::Status::ok(); }
        std::string path;
        if (!win32CoreFoundationURLValue(frame, frame.generalPurpose[0], path) || path.empty()) {
            setStatus(frame, kErrSecParam); return core::Status::ok();
        }
        auto* out = writableGuestBytes(frame, frame.generalPurpose[2], sizeof(uint64_t));
        if (out == nullptr) return core::Status::error(core::StatusCode::InvalidFormat,
                                                       "SecStaticCodeRef output is unmapped");
        auto object = std::make_unique<StaticCode>();
        object->path = std::filesystem::path(path).string();
        uint64_t token = 0;
        { std::lock_guard lock(state().mutex); token = storeHandle(state().staticCodes, std::move(object)); }
        std::memcpy(out, &token, sizeof(token));
        setStatus(frame, 0);
        return core::Status::ok();
    }, guestAddress);
}

core::Status bindStaticCodeCheck(
    std::string_view identity, exec::AArch64HostCallBridge& bridge, uint64_t& guestAddress) {
    return bindWin32ProviderCall("Security", identity, bridge, [](auto& frame) {
        if (frame.generalPurpose[3] != 0) {
            auto* errorOut = writableGuestBytes(frame, frame.generalPurpose[3], sizeof(uint64_t));
            if (errorOut == nullptr) return core::Status::error(core::StatusCode::InvalidFormat,
                                                                "CFErrorRef output is unmapped");
            const uint64_t nullError = 0;
            std::memcpy(errorOut, &nullError, sizeof(nullError));
        }
        StaticCode code;
        std::optional<Requirement> requirement;
        {
            std::lock_guard lock(state().mutex);
            const auto foundCode = state().staticCodes.find(frame.generalPurpose[0]);
            if (foundCode == state().staticCodes.end()) {
                setStatus(frame, kErrSecCSInvalidObjectRef); return core::Status::ok();
            }
            code = *foundCode->second;
            if (frame.generalPurpose[2] != 0) {
                const auto foundReq = state().requirements.find(frame.generalPurpose[2]);
                if (foundReq == state().requirements.end()) {
                    setStatus(frame, kErrSecCSInvalidObjectRef); return core::Status::ok();
                }
                requirement = *foundReq->second;
            }
        }
        setStatus(frame, checkValidity(code, requirement ? &*requirement : nullptr));
        return core::Status::ok();
    }, guestAddress);
}

// Authorization Services: Windows has no equivalent policy database. The
// conservative contract is a real opaque handle (so create/free/externalize
// round-trips work) plus fail-closed rights queries. Guests handle
// errAuthorizationDenied as "user lacks the right" (Authorization.h).
core::Status bindAuthorization(
    std::string_view identity, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress) {
    const std::string symbol(bareSymbol(identity));
    return bindWin32ProviderCall("Security", identity, bridge,
        [symbol](auto& frame) -> core::Status {
            if (symbol == "AuthorizationCreate") {
                if (frame.generalPurpose[3] == 0) {
                    setStatus(frame, kErrSecParam);
                    return core::Status::ok();
                }
                auto* out = writableGuestBytes(
                    frame, frame.generalPurpose[3], sizeof(uint64_t));
                if (out == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "AuthorizationRef output is unmapped");
                }
                uint64_t token = 0;
                {
                    std::lock_guard lock(state().mutex);
                    token = state().nextAuthorization++;
                    state().authorizations.emplace(token, 0U);
                }
                std::memcpy(out, &token, sizeof(token));
                setStatus(frame, 0);
                return core::Status::ok();
            }
            if (symbol == "AuthorizationFree") {
                if (frame.generalPurpose[0] == 0) {
                    setStatus(frame, kErrAuthorizationInvalidRef);
                    return core::Status::ok();
                }
                std::lock_guard lock(state().mutex);
                const auto erased = state().authorizations.erase(frame.generalPurpose[0]);
                setStatus(frame, erased == 0 ? kErrAuthorizationInvalidRef : 0);
                return core::Status::ok();
            }
            if (symbol == "AuthorizationCopyRights") {
                if (frame.generalPurpose[4] != 0) {
                    auto* out = writableGuestBytes(
                        frame, frame.generalPurpose[4], sizeof(uint64_t));
                    if (out == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "AuthorizationRightsRef output is unmapped");
                    }
                    const uint64_t noRights = 0;
                    std::memcpy(out, &noRights, sizeof(noRights));
                }
                setStatus(frame, kErrAuthorizationDenied);
                return core::Status::ok();
            }
            if (symbol == "AuthorizationMakeExternalForm") {
                if (frame.generalPurpose[1] == 0) {
                    setStatus(frame, kErrSecParam);
                    return core::Status::ok();
                }
                // AuthorizationExternalForm is 32 opaque bytes.
                auto* form = writableGuestBytes(frame, frame.generalPurpose[1], 32);
                if (form == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "AuthorizationExternalForm is unmapped");
                }
                std::memset(form, 0, 32);
                uint64_t token = 0;
                {
                    std::lock_guard lock(state().mutex);
                    token = frame.generalPurpose[0];
                    if (state().authorizations.find(token) ==
                        state().authorizations.end()) {
                        setStatus(frame, kErrAuthorizationInvalidRef);
                        return core::Status::ok();
                    }
                }
                std::memcpy(form, &token, sizeof(token));
                setStatus(frame, 0);
                return core::Status::ok();
            }
            if (symbol == "AuthorizationRightGet") {
                if (frame.generalPurpose[1] != 0) {
                    auto* out = writableGuestBytes(
                        frame, frame.generalPurpose[1], sizeof(uint64_t));
                    if (out == nullptr) {
                        return core::Status::error(
                            core::StatusCode::InvalidFormat,
                            "CFDictionaryRef output is unmapped");
                    }
                    const uint64_t noDefinition = 0;
                    std::memcpy(out, &noDefinition, sizeof(noDefinition));
                }
                // No local rights policy: the requested right is undefined.
                setStatus(frame, kErrAuthorizationDenied);
                return core::Status::ok();
            }
            // AuthorizationRightSet: accept and ignore. It mutates the system
            // policy database, which does not exist here; it grants nothing
            // because AuthorizationCopyRights still fails closed.
            setStatus(frame, 0);
            return core::Status::ok();
        }, guestAddress);
}

}  // namespace

bool isWin32SecurityInstallName(std::string_view installName) noexcept {
    const auto slash = installName.find_last_of("/\\");
    const auto base = slash == std::string_view::npos ? installName : installName.substr(slash + 1);
    return base == "Security" || base == "MU";
}

Win32SecurityRuntimeData win32SecurityRuntimeData() noexcept {
    if (!ensureConstants()) return {};
    return {reinterpret_cast<uint64_t>(state().constantSlots.data()),
            state().constantSlots.size() * sizeof(uint64_t)};
}

core::Status resolveWin32SecurityProviderSymbol(
    std::string_view symbolName, uint64_t& guestAddress, bool& handled) {
    guestAddress = 0;
    handled = true;
    auto status = ensureConstants();
    if (!status) return status;
    const auto symbol = bareSymbol(symbolName);
    for (size_t index = 0; index < kKeychainConstants.size(); ++index) {
        if (symbol == kKeychainConstants[index].first) {
            guestAddress = reinterpret_cast<uint64_t>(&state().constantSlots[index]);
            return core::Status::ok();
        }
    }
    if (symbol.starts_with("kSec") || symbol == "_kSecRandomDefault") {
        std::lock_guard lock(state().mutex);
        const auto existing = state().dynamicConstantSlots.find(std::string(symbol));
        if (existing != state().dynamicConstantSlots.end()) {
            guestAddress = reinterpret_cast<uint64_t>(
                &state().constantSlots[existing->second]);
            return core::Status::ok();
        }
        if (state().nextConstantSlot < state().constantSlots.size()) {
            const size_t slot = state().nextConstantSlot++;
            uint64_t value = 0;
            if (symbol != "kSecRandomDefault" && symbol != "_kSecRandomDefault") {
                value = win32CoreFoundationCreateString(symbol, true);
            }
            state().constantSlots[slot] = value;
            state().dynamicConstantSlots.emplace(std::string(symbol), slot);
            guestAddress = reinterpret_cast<uint64_t>(&state().constantSlots[slot]);
            return core::Status::ok();
        }
    }
    handled = false;
    return core::Status::ok();
}

core::Status bindWin32SecurityProviderSymbol(
    std::string_view symbolName, exec::AArch64HostCallBridge& bridge,
    uint64_t& guestAddress, bool& handled) {
    auto status = resolveWin32SecurityProviderSymbol(
        symbolName, guestAddress, handled);
    if (!status || handled) return status;
    const auto symbol = bareSymbol(symbolName);
    handled = true;
    if (symbol == "SecItemCopyMatching")
        return bindItemCopyMatching(symbolName, bridge, guestAddress);
    if (symbol == "SecRequirementCreateWithString")
        return bindRequirementCreate(symbolName, bridge, guestAddress);
    if (symbol == "SecStaticCodeCreateWithPath")
        return bindStaticCodeCreate(symbolName, bridge, guestAddress);
    if (symbol == "SecStaticCodeCheckValidityWithErrors")
        return bindStaticCodeCheck(symbolName, bridge, guestAddress);
    if (symbol.starts_with("Authorization")) {
        return bindAuthorization(symbolName, bridge, guestAddress);
    }
    if (symbol == "SecRandomCopyBytes") {
        return bindWin32ProviderCall("Security", symbolName, bridge,
            [](auto& frame) -> core::Status {
                const size_t count = static_cast<size_t>(frame.generalPurpose[1]);
                if (count != 0) {
                    auto* out = writableGuestBytes(frame, frame.generalPurpose[2], count);
                    if (out == nullptr) {
                        return core::Status::error(core::StatusCode::InvalidFormat,
                                                   "SecRandomCopyBytes buffer is unmapped");
                    }
                    std::random_device device;
                    for (size_t index = 0; index < count; ++index) {
                        out[index] = static_cast<uint8_t>(device() & 0xFF);
                    }
                }
                frame.generalPurpose[0] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "SecCopyErrorMessageString") {
        return bindWin32ProviderCall("Security", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] =
                    win32CoreFoundationCreateString("Security error", false);
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "SecCertificateGetTypeID" || symbol == "SecIdentityGetTypeID" ||
        symbol == "SecKeyGetTypeID") {
        return bindWin32ProviderCall("Security", symbolName, bridge,
            [](auto& frame) {
                frame.generalPurpose[0] = 0x4d5345530001ULL;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol == "SecCertificateNotValidAfter" ||
        symbol == "SecCertificateNotValidBefore") {
        return bindWin32ProviderCall("Security", symbolName, bridge,
            [](auto& frame) {
                frame.vectors[0][0] = 0;
                frame.vectors[0][1] = 0;
                return core::Status::ok();
            }, guestAddress);
    }
    if (symbol.starts_with("Sec")) {
        const bool returnsBoolean = symbol == "SecTrustEvaluateWithError" ||
            symbol == "SecCertificateIsSelfSigned";
        const bool returnsCount = symbol == "SecTrustGetCertificateCount" ||
            symbol == "SecTrustGetCertificateAtIndex";
        const bool statusFunction =
            (symbol.starts_with("SecItem") ||
             symbol.starts_with("SecKeychain") ||
             symbol.starts_with("SecTrust") ||
             symbol.starts_with("SecTrustSettings") ||
             symbol.starts_with("SecCode") ||
             symbol.starts_with("SecStaticCode") ||
             symbol.starts_with("SecRequirement") ||
             symbol.starts_with("SecAccess") ||
             symbol.starts_with("SecACL") ||
             symbol == "SecCertificateAddToKeychain" ||
             symbol == "SecIdentityCreate" ||
             symbol == "SecIdentitySignCertificateWithParameters") &&
            !returnsBoolean && !returnsCount;
        return bindWin32ProviderCall("Security", symbolName, bridge,
            [statusFunction](auto& frame) {
                if (statusFunction) {
                    frame.generalPurpose[0] = static_cast<uint64_t>(
                        static_cast<int64_t>(-4));  // errSecUnimplemented
                } else {
                    frame.generalPurpose[0] = 0;
                }
                return core::Status::ok();
            }, guestAddress);
    }
    handled = false;
    guestAddress = 0;
    return core::Status::ok();
}

}  // namespace mosaic::runtime::detail

#endif
