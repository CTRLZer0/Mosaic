/*
 * Mosaic — JNI registered-native DEX invoker implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Converts DEX register words to the integer/reference portion of the
 *         JNI AArch64 ABI and executes exact RegisterNatives bindings through
 *         AndroidNativeCallGate. All jobject capabilities are owned by the
 *         AndroidJniRuntime reference table. FP arguments/returns fail closed.
 * Changelog:
 * - 2026-09-01: reuse runtime local/global reference capabilities for jobjects.
 * - 2026-09-01: initial primitive/reference native dispatch implementation.
 */
#include <mosaic/android/AndroidJniMethodInvoker.h>

#include <mosaic/android/AndroidExecution.h>
#include <mosaic/android/AndroidJniBootstrap.h>
#include <mosaic/android/AndroidJniRegistry.h>
#include <mosaic/android/AndroidJniRuntime.h>

#include <cstdint>
#include <new>
#include <string_view>
#include <utility>
#include <vector>

namespace mosaic::android {
namespace {

constexpr uint32_t kAccStatic = 0x0008u;
constexpr size_t kMaximumNativeArguments = 256;

enum class JniTypeKind : uint8_t {
    Void,
    Boolean,
    Byte,
    Char,
    Short,
    Int,
    Long,
    Float,
    Double,
    Reference,
};

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

core::Status parseJniType(std::string_view signature,
                          size_t& cursor,
                          bool allowVoid,
                          JniTypeKind& out) {
    if (cursor >= signature.size()) return invalid("JNI signature ends inside a type");
    const char code = signature[cursor++];
    switch (code) {
        case 'V':
            if (!allowVoid) return invalid("JNI method parameter cannot be void");
            out = JniTypeKind::Void;
            return core::Status::ok();
        case 'Z': out = JniTypeKind::Boolean; return core::Status::ok();
        case 'B': out = JniTypeKind::Byte; return core::Status::ok();
        case 'C': out = JniTypeKind::Char; return core::Status::ok();
        case 'S': out = JniTypeKind::Short; return core::Status::ok();
        case 'I': out = JniTypeKind::Int; return core::Status::ok();
        case 'J': out = JniTypeKind::Long; return core::Status::ok();
        case 'F': out = JniTypeKind::Float; return core::Status::ok();
        case 'D': out = JniTypeKind::Double; return core::Status::ok();
        case 'L': {
            const size_t semicolon = signature.find(';', cursor);
            if (semicolon == std::string_view::npos || semicolon == cursor) {
                return invalid("JNI object descriptor is malformed");
            }
            cursor = semicolon + 1;
            out = JniTypeKind::Reference;
            return core::Status::ok();
        }
        case '[': {
            while (cursor < signature.size() && signature[cursor] == '[') ++cursor;
            if (cursor >= signature.size()) return invalid("JNI array descriptor is truncated");
            JniTypeKind element = JniTypeKind::Void;
            auto status = parseJniType(signature, cursor, false, element);
            if (!status) return status;
            if (element == JniTypeKind::Void) return invalid("JNI array element cannot be void");
            out = JniTypeKind::Reference;
            return core::Status::ok();
        }
        default:
            return invalid("JNI signature contains an unknown type code");
    }
}

uint64_t widenIntArgument(JniTypeKind kind, uint32_t word) noexcept {
    switch (kind) {
        case JniTypeKind::Boolean:
            return word == 0 ? 0u : 1u;
        case JniTypeKind::Byte:
            return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(word)));
        case JniTypeKind::Char:
            return static_cast<uint16_t>(word);
        case JniTypeKind::Short:
            return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int16_t>(word)));
        case JniTypeKind::Int:
            return static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(word)));
        default:
            return word;
    }
}

uint32_t narrowIntResult(JniTypeKind kind, int32_t value) noexcept {
    switch (kind) {
        case JniTypeKind::Boolean:
            return value == 0 ? 0u : 1u;
        case JniTypeKind::Byte:
            return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(value)));
        case JniTypeKind::Char:
            return static_cast<uint16_t>(value);
        case JniTypeKind::Short:
            return static_cast<uint32_t>(static_cast<int32_t>(static_cast<int16_t>(value)));
        case JniTypeKind::Int:
        default:
            return static_cast<uint32_t>(value);
    }
}

}  // namespace

struct AndroidJniMethodInvoker::Impl {
    std::shared_ptr<AndroidJniRuntime> runtime;
    std::shared_ptr<AndroidNativeCallGate> callGate;

    Impl(std::shared_ptr<AndroidJniRuntime> runtimeValue,
         std::shared_ptr<AndroidNativeCallGate> callGateValue)
        : runtime(std::move(runtimeValue)),
          callGate(std::move(callGateValue)) {}

    core::Status objectReference(AndroidObjectHandle handle, uint64_t& out) {
        return runtime->makeLocalObjectReference(handle, out);
    }

    core::Status objectHandle(uint64_t reference, AndroidObjectHandle& out) {
        return runtime->resolveObjectReference(reference, out);
    }

    core::Status invoke(const DexMethodDefinition& method,
                        std::span<const DexRegister> incomingWords,
                        DexResult& result) {
        result = {};
        const auto registry = runtime->registry();
        if (!registry) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "JNI runtime has no native-method registry");
        }
        if (!runtime->references()) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "JNI runtime has no reference capability table");
        }

        AndroidJniRegisteredMethod registered;
        auto status = registry->lookup(method.classDescriptor, method.name,
                                       method.prototypeDescriptor, registered);
        if (!status) return status;
        const bool isStatic = (method.accessFlags & kAccStatic) != 0;
        if (registered.isStatic != isStatic) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "JNI registered method staticness differs from DEX metadata");
        }

        uint64_t envAddress = 0;
        status = runtime->attachCurrentThread(envAddress);
        if (!status) return status;

        std::vector<uint64_t> arguments;
        try {
            if (incomingWords.size() > kMaximumNativeArguments * 2u) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "JNI native DEX argument word count is excessive");
            }
            arguments.reserve(incomingWords.size() + 2u);
        } catch (const std::bad_alloc&) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "JNI native argument vector allocation failed");
        }
        arguments.push_back(envAddress);

        size_t wordIndex = 0;
        if (isStatic) {
            uint64_t classHandle = 0;
            status = runtime->findClass(method.classDescriptor, classHandle);
            if (!status) return status;
            arguments.push_back(classHandle);
        } else {
            if (incomingWords.empty() || incomingWords.front() == 0) {
                return invalid("JNI instance native method has no receiver");
            }
            uint64_t receiver = 0;
            status = objectReference(incomingWords.front(), receiver);
            if (!status) return status;
            arguments.push_back(receiver);
            wordIndex = 1;
        }

        const std::string_view signature = method.prototypeDescriptor;
        if (signature.size() < 3 || signature.front() != '(') {
            return invalid("JNI native method prototype is malformed");
        }
        size_t cursor = 1;
        size_t parameterCount = 0;
        while (cursor < signature.size() && signature[cursor] != ')') {
            if (++parameterCount > kMaximumNativeArguments) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "JNI native method parameter count is excessive");
            }
            JniTypeKind kind = JniTypeKind::Void;
            status = parseJniType(signature, cursor, false, kind);
            if (!status) return status;
            if (kind == JniTypeKind::Float || kind == JniTypeKind::Double) {
                return unsupported("JNI floating-point parameters require FP/SIMD call-gate support");
            }
            if (kind == JniTypeKind::Long) {
                if (wordIndex + 2u > incomingWords.size()) {
                    return invalid("JNI jlong parameter exceeds DEX incoming register words");
                }
                const uint64_t value = static_cast<uint64_t>(incomingWords[wordIndex]) |
                    (static_cast<uint64_t>(incomingWords[wordIndex + 1u]) << 32u);
                arguments.push_back(value);
                wordIndex += 2u;
                continue;
            }
            if (wordIndex >= incomingWords.size()) {
                return invalid("JNI native parameter exceeds DEX incoming register words");
            }
            if (kind == JniTypeKind::Reference) {
                uint64_t reference = 0;
                status = objectReference(incomingWords[wordIndex], reference);
                if (!status) return status;
                arguments.push_back(reference);
            } else {
                arguments.push_back(widenIntArgument(kind, incomingWords[wordIndex]));
            }
            ++wordIndex;
        }
        if (cursor >= signature.size() || signature[cursor] != ')') {
            return invalid("JNI native method prototype has no closing parenthesis");
        }
        ++cursor;
        JniTypeKind returnKind = JniTypeKind::Void;
        status = parseJniType(signature, cursor, true, returnKind);
        if (!status) return status;
        if (cursor != signature.size()) {
            return invalid("JNI native method prototype has trailing data");
        }
        if (wordIndex != incomingWords.size()) {
            return invalid("JNI native method DEX argument word count does not match prototype");
        }

        switch (returnKind) {
            case JniTypeKind::Void:
                status = callGate->callVoid(registered.functionAddress, arguments);
                if (!status) return status;
                result.kind = DexValueKind::Void;
                return core::Status::ok();
            case JniTypeKind::Boolean:
            case JniTypeKind::Byte:
            case JniTypeKind::Char:
            case JniTypeKind::Short:
            case JniTypeKind::Int: {
                int32_t value = 0;
                status = callGate->callInt32(registered.functionAddress, arguments, value);
                if (!status) return status;
                result.kind = DexValueKind::Int32;
                result.bits = narrowIntResult(returnKind, value);
                return core::Status::ok();
            }
            case JniTypeKind::Long: {
                uint64_t value = 0;
                status = callGate->callUInt64(registered.functionAddress, arguments, value);
                if (!status) return status;
                result.kind = DexValueKind::Wide64;
                result.bits = value;
                return core::Status::ok();
            }
            case JniTypeKind::Reference: {
                uint64_t reference = 0;
                status = callGate->callUInt64(registered.functionAddress, arguments, reference);
                if (!status) return status;
                AndroidObjectHandle handle = 0;
                status = objectHandle(reference, handle);
                if (!status) return status;
                result.kind = DexValueKind::ObjectReference;
                result.bits = handle;
                return core::Status::ok();
            }
            case JniTypeKind::Float:
            case JniTypeKind::Double:
                return unsupported("JNI floating-point returns require FP/SIMD call-gate support");
        }
        return core::Status::error(core::StatusCode::InternalError,
                                   "JNI native return kind fell outside dispatcher");
    }
};

AndroidJniMethodInvoker::AndroidJniMethodInvoker(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

core::Status AndroidJniMethodInvoker::create(
    std::shared_ptr<AndroidExecutionContext> execution,
    std::shared_ptr<AndroidJniRuntime> runtime,
    std::shared_ptr<AndroidNativeCallGate> callGate,
    std::shared_ptr<AndroidJniMethodInvoker>& out) {
    out.reset();
    if (!execution || !runtime || !callGate) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "JNI method invoker requires execution, runtime and call gate owners");
    }
    if (!runtime->registry() || !runtime->references()) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI method invoker runtime is missing registry/reference services");
    }
    try {
        auto impl = std::make_unique<Impl>(std::move(runtime), std::move(callGate));
        out = std::shared_ptr<AndroidJniMethodInvoker>(
            new AndroidJniMethodInvoker(std::move(impl)));
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI method invoker allocation failed");
    }
    execution->setNativeMethodInvoker(out);
    return core::Status::ok();
}

core::Status AndroidJniMethodInvoker::invokeNativeMethod(
    const DexMethodDefinition& method,
    std::span<const DexRegister> incomingWords,
    DexResult& result) {
    result = {};
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI method invoker is detached");
    }
    return impl_->invoke(method, incomingWords, result);
}

}  // namespace mosaic::android
