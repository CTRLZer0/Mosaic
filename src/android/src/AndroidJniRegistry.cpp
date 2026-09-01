/*
 * Mosaic — Android JNI native-method registry.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Atomic RegisterNatives validation and lookup over loaded DEX + ELF state.
 * Changelog:
 * - 2026-09-01: commit RegisterNatives with copy-then-swap atomicity.
 * - 2026-09-01: initial native registration implementation.
 */
#include <mosaic/android/AndroidJniRegistry.h>

#include <algorithm>
#include <new>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mosaic::android {
namespace {

constexpr uint32_t kAccStatic = 0x0008u;
constexpr uint32_t kAccNative = 0x0100u;
constexpr size_t kMaximumRegisteredMethods = 65'536;
constexpr size_t kMaximumMethodsPerRegistration = 4'096;
constexpr size_t kMaximumClassDescriptorBytes = 1'024;
constexpr size_t kMaximumMethodNameBytes = 512;
constexpr size_t kMaximumSignatureBytes = 2'048;

bool validText(std::string_view value, size_t maximum) noexcept {
    return !value.empty() && value.size() <= maximum &&
           value.find('\0') == std::string_view::npos;
}

bool validClassDescriptor(std::string_view descriptor) noexcept {
    return validText(descriptor, kMaximumClassDescriptorBytes) &&
           descriptor.size() >= 2 && descriptor.front() == 'L' && descriptor.back() == ';';
}

}  // namespace

core::Status AndroidJniRegistry::create(
    std::shared_ptr<AndroidExecutionContext> execution,
    std::shared_ptr<AndroidNativeLoadedNamespace> nativeNamespace,
    std::shared_ptr<AndroidJniRegistry>& out) {
    out.reset();
    if (!execution || !nativeNamespace) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Android JNI registry requires execution and native namespace owners");
    }
    try {
        out = std::shared_ptr<AndroidJniRegistry>(
            new AndroidJniRegistry(execution, std::move(nativeNamespace)));
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Android JNI registry allocation failed");
    }
    return core::Status::ok();
}

std::string AndroidJniRegistry::key(std::string_view classDescriptor,
                                    std::string_view name,
                                    std::string_view signature) {
    std::string value;
    value.reserve(classDescriptor.size() + name.size() + signature.size() + 2);
    value.append(classDescriptor);
    value.push_back('\0');
    value.append(name);
    value.push_back('\0');
    value.append(signature);
    return value;
}

core::Status AndroidJniRegistry::registerNatives(
    std::string_view classDescriptor,
    std::span<const AndroidJniNativeMethodRegistration> methods) {
    if (!validClassDescriptor(classDescriptor)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "JNI RegisterNatives class descriptor is invalid");
    }
    if (methods.empty() || methods.size() > kMaximumMethodsPerRegistration) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI RegisterNatives method count is empty or excessive");
    }
    const auto execution = execution_.lock();
    if (!execution || !nativeNamespace_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI RegisterNatives runtime owners are no longer available");
    }

    DexClassDefinition klass;
    auto status = execution->resolveApplicationClass(classDescriptor, klass);
    if (!status) return status;

    std::vector<AndroidJniRegisteredMethod> validated;
    std::vector<std::string> validatedKeys;
    std::unordered_set<std::string> uniqueKeys;
    try {
        validated.reserve(methods.size());
        validatedKeys.reserve(methods.size());
        uniqueKeys.reserve(methods.size());
        for (const auto& registration : methods) {
            if (!validText(registration.name, kMaximumMethodNameBytes) ||
                !validText(registration.signature, kMaximumSignatureBytes) ||
                registration.functionAddress == 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "JNI RegisterNatives contains invalid name/signature/function");
            }
            if (!androidNativeRuntimeAddressExecutable(*nativeNamespace_,
                                                       registration.functionAddress)) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "JNI RegisterNatives function is outside executable guest PT_LOAD memory");
            }

            DexMethodDefinition method;
            status = execution->resolveApplicationMethod(classDescriptor,
                                                         registration.name,
                                                         registration.signature,
                                                         method);
            if (!status) return status;
            if ((method.accessFlags & kAccNative) == 0 || method.codeOffset != 0) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "JNI RegisterNatives target is not a native DEX method");
            }

            std::string methodKey = key(classDescriptor,
                                        registration.name,
                                        registration.signature);
            if (!uniqueKeys.emplace(methodKey).second) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "JNI RegisterNatives contains duplicate method identities");
            }
            validatedKeys.push_back(methodKey);
            validated.push_back(AndroidJniRegisteredMethod{
                std::string(classDescriptor), registration.name, registration.signature,
                registration.functionAddress, (method.accessFlags & kAccStatic) != 0,
            });
        }
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI RegisterNatives validation allocation failed");
    }

    std::lock_guard lock(mutex_);
    if (methods_.size() > kMaximumRegisteredMethods) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI native registry already exceeds configured limit");
    }
    size_t additions = 0;
    for (const auto& methodKey : validatedKeys) {
        if (methods_.find(methodKey) == methods_.end()) ++additions;
    }
    if (additions > kMaximumRegisteredMethods - methods_.size()) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI native registry exceeds method limit");
    }

    try {
        auto next = methods_;
        next.reserve(methods_.size() + additions);
        for (size_t index = 0; index < validated.size(); ++index) {
            next.insert_or_assign(validatedKeys[index], validated[index]);
        }
        methods_.swap(next);
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI native registry commit allocation failed");
    }
    return core::Status::ok();
}

core::Status AndroidJniRegistry::unregisterNatives(std::string_view classDescriptor) {
    if (!validClassDescriptor(classDescriptor)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "JNI UnregisterNatives class descriptor is invalid");
    }
    std::lock_guard lock(mutex_);
    for (auto iterator = methods_.begin(); iterator != methods_.end();) {
        if (iterator->second.classDescriptor == classDescriptor) {
            iterator = methods_.erase(iterator);
        } else {
            ++iterator;
        }
    }
    return core::Status::ok();
}

core::Status AndroidJniRegistry::lookup(std::string_view classDescriptor,
                                        std::string_view name,
                                        std::string_view signature,
                                        AndroidJniRegisteredMethod& out) const {
    out = {};
    if (!validClassDescriptor(classDescriptor) ||
        !validText(name, kMaximumMethodNameBytes) ||
        !validText(signature, kMaximumSignatureBytes)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "JNI native lookup identity is invalid");
    }
    std::lock_guard lock(mutex_);
    const auto iterator = methods_.find(key(classDescriptor, name, signature));
    if (iterator == methods_.end()) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "JNI native method is not registered");
    }
    out = iterator->second;
    return core::Status::ok();
}

size_t AndroidJniRegistry::registeredMethodCount() const noexcept {
    std::lock_guard lock(mutex_);
    return methods_.size();
}

}  // namespace mosaic::android
