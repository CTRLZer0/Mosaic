/*
 * Mosaic — Android JNI reference capability table implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Bounded local/global JNI reference storage with thread-scoped local
 *         lifetime and identity-preserving duplication.
 * Changelog:
 * - 2026-09-01: initial reference capability implementation.
 */
#include <mosaic/android/AndroidJniReferences.h>

#include <limits>
#include <mutex>
#include <new>
#include <thread>
#include <unordered_map>
#include <utility>

namespace mosaic::android {
namespace {

constexpr uint64_t kReferenceMagic = 0x4d4f534149434a52ull;  // MOSAICJR
constexpr size_t kMaximumReferences = 65'536;
constexpr size_t kMaximumGlobalReferences = 16'384;
constexpr size_t kMaximumClassDescriptorBytes = 1'024;

bool validClassDescriptor(std::string_view descriptor) noexcept {
    if (descriptor.empty() || descriptor.size() > kMaximumClassDescriptorBytes ||
        descriptor.find('\0') != std::string_view::npos) {
        return false;
    }
    if (descriptor.front() == '[') return descriptor.size() >= 2;
    return descriptor.size() >= 2 && descriptor.front() == 'L' &&
           descriptor.back() == ';';
}

}  // namespace

struct AndroidJniReferenceTable::Impl {
    struct Reference {
        uint64_t magic = kReferenceMagic;
        AndroidJniReferenceStrength strength = AndroidJniReferenceStrength::Local;
        std::thread::id ownerThread;
        AndroidJniReferenceTarget target;
    };

    std::weak_ptr<AndroidExecutionContext> execution;
    mutable std::mutex mutex;
    std::unordered_map<uint64_t, std::unique_ptr<Reference>> references;
    size_t globalReferences = 0;

    explicit Impl(std::shared_ptr<AndroidExecutionContext> executionValue)
        : execution(std::move(executionValue)) {}

    core::Status insert(AndroidJniReferenceTarget target,
                        AndroidJniReferenceStrength strength,
                        uint64_t& outReference) {
        outReference = 0;
        std::lock_guard lock(mutex);
        if (references.size() >= kMaximumReferences) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "JNI reference capability limit exceeded");
        }
        if (strength == AndroidJniReferenceStrength::Global &&
            globalReferences >= kMaximumGlobalReferences) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "JNI global-reference limit exceeded");
        }

        try {
            references.reserve(references.size() + 1);
            auto reference = std::make_unique<Reference>();
            reference->strength = strength;
            if (strength == AndroidJniReferenceStrength::Local) {
                reference->ownerThread = std::this_thread::get_id();
            }
            reference->target = std::move(target);
            const uint64_t address = static_cast<uint64_t>(
                reinterpret_cast<uintptr_t>(reference.get()));
            if (address == 0 || references.contains(address)) {
                return core::Status::error(core::StatusCode::IntegrityFailure,
                                           "JNI reference capability address collided");
            }
            references.emplace(address, std::move(reference));
            if (strength == AndroidJniReferenceStrength::Global) ++globalReferences;
            outReference = address;
            return core::Status::ok();
        } catch (const std::bad_alloc&) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "JNI reference capability allocation failed");
        }
    }

    core::Status targetFor(uint64_t reference,
                           AndroidJniReferenceTarget& out) const {
        out = {};
        if (reference == 0) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "JNI null reference has no target identity");
        }
        std::lock_guard lock(mutex);
        const auto iterator = references.find(reference);
        if (iterator == references.end() || !iterator->second ||
            iterator->second->magic != kReferenceMagic) {
            return core::Status::error(core::StatusCode::NotFound,
                                       "JNI reference capability is not live");
        }
        try {
            out = iterator->second->target;
        } catch (const std::bad_alloc&) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "JNI reference target copy failed");
        }
        return core::Status::ok();
    }
};

AndroidJniReferenceTable::AndroidJniReferenceTable(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

core::Status AndroidJniReferenceTable::create(
    std::shared_ptr<AndroidExecutionContext> execution,
    std::shared_ptr<AndroidJniReferenceTable>& out) {
    out.reset();
    if (!execution) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "JNI reference table requires an execution context");
    }
    try {
        out = std::shared_ptr<AndroidJniReferenceTable>(
            new AndroidJniReferenceTable(std::make_unique<Impl>(std::move(execution))));
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI reference table allocation failed");
    }
}

core::Status AndroidJniReferenceTable::makeObject(
    AndroidObjectHandle object,
    AndroidJniReferenceStrength strength,
    uint64_t& outReference) {
    outReference = 0;
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI reference table is detached");
    }
    if (object == 0) return core::Status::ok();
    const auto execution = impl_->execution.lock();
    if (!execution || execution->object(object) == nullptr) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "JNI object reference targets an invalid DEX object handle");
    }
    AndroidJniReferenceTarget target;
    target.kind = AndroidJniReferenceTargetKind::Object;
    target.object = object;
    return impl_->insert(std::move(target), strength, outReference);
}

core::Status AndroidJniReferenceTable::makeClass(
    std::string_view classDescriptor,
    AndroidJniReferenceStrength strength,
    uint64_t& outReference) {
    outReference = 0;
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI reference table is detached");
    }
    if (!validClassDescriptor(classDescriptor)) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "JNI class reference descriptor is invalid");
    }
    try {
        AndroidJniReferenceTarget target;
        target.kind = AndroidJniReferenceTargetKind::Class;
        target.classDescriptor.assign(classDescriptor);
        return impl_->insert(std::move(target), strength, outReference);
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI class reference descriptor allocation failed");
    }
}

core::Status AndroidJniReferenceTable::duplicate(
    uint64_t sourceReference,
    AndroidJniReferenceStrength strength,
    uint64_t& outReference) {
    outReference = 0;
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI reference table is detached");
    }
    if (sourceReference == 0) return core::Status::ok();
    AndroidJniReferenceTarget source;
    auto status = impl_->targetFor(sourceReference, source);
    if (!status) return status;
    return impl_->insert(std::move(source), strength, outReference);
}

core::Status AndroidJniReferenceTable::release(
    uint64_t reference,
    AndroidJniReferenceStrength expectedStrength) {
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI reference table is detached");
    }
    if (reference == 0) return core::Status::ok();

    std::lock_guard lock(impl_->mutex);
    const auto iterator = impl_->references.find(reference);
    if (iterator == impl_->references.end() || !iterator->second ||
        iterator->second->magic != kReferenceMagic) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "JNI reference capability is not live");
    }
    const auto strength = iterator->second->strength;
    if (strength != expectedStrength) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "JNI reference deletion used the wrong reference strength");
    }
    if (strength == AndroidJniReferenceStrength::Local &&
        iterator->second->ownerThread != std::this_thread::get_id()) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "JNI local reference belongs to another thread");
    }
    if (strength == AndroidJniReferenceStrength::Global) {
        if (impl_->globalReferences == 0) {
            return core::Status::error(core::StatusCode::IntegrityFailure,
                                       "JNI global-reference accounting underflow");
        }
        --impl_->globalReferences;
    }
    impl_->references.erase(iterator);
    return core::Status::ok();
}

core::Status AndroidJniReferenceTable::target(
    uint64_t reference,
    AndroidJniReferenceTarget& out) const {
    if (!impl_) {
        out = {};
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "JNI reference table is detached");
    }
    return impl_->targetFor(reference, out);
}

core::Status AndroidJniReferenceTable::resolveObject(
    uint64_t reference,
    AndroidObjectHandle& outObject) const {
    outObject = 0;
    if (reference == 0) return core::Status::ok();
    AndroidJniReferenceTarget resolved;
    auto status = target(reference, resolved);
    if (!status) return status;
    if (resolved.kind != AndroidJniReferenceTargetKind::Object) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "JNI reference is not an object capability");
    }
    outObject = resolved.object;
    return core::Status::ok();
}

core::Status AndroidJniReferenceTable::resolveClass(
    uint64_t reference,
    std::string& outDescriptor) const {
    outDescriptor.clear();
    AndroidJniReferenceTarget resolved;
    auto status = target(reference, resolved);
    if (!status) return status;
    if (resolved.kind != AndroidJniReferenceTargetKind::Class) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "JNI reference is not a class capability");
    }
    try {
        outDescriptor = std::move(resolved.classDescriptor);
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI class reference resolution allocation failed");
    }
    return core::Status::ok();
}

core::Status AndroidJniReferenceTable::sameObject(
    uint64_t lhs,
    uint64_t rhs,
    bool& outSame) const {
    outSame = false;
    if (lhs == 0 || rhs == 0) {
        outSame = lhs == rhs;
        return core::Status::ok();
    }
    AndroidJniReferenceTarget left;
    AndroidJniReferenceTarget right;
    auto status = target(lhs, left);
    if (!status) return status;
    status = target(rhs, right);
    if (!status) return status;
    if (left.kind != right.kind) {
        outSame = false;
        return core::Status::ok();
    }
    if (left.kind == AndroidJniReferenceTargetKind::Object) {
        outSame = left.object == right.object;
    } else {
        outSame = left.classDescriptor == right.classDescriptor;
    }
    return core::Status::ok();
}

void AndroidJniReferenceTable::releaseLocalsForThread(std::thread::id thread) noexcept {
    if (!impl_) return;
    try {
        std::lock_guard lock(impl_->mutex);
        for (auto iterator = impl_->references.begin();
             iterator != impl_->references.end();) {
            const auto* reference = iterator->second.get();
            if (reference != nullptr &&
                reference->strength == AndroidJniReferenceStrength::Local &&
                reference->ownerThread == thread) {
                iterator = impl_->references.erase(iterator);
            } else {
                ++iterator;
            }
        }
    } catch (...) {
        // Destruction/detach cleanup must not cross the runtime boundary.
    }
}

size_t AndroidJniReferenceTable::referenceCount() const noexcept {
    if (!impl_) return 0;
    try {
        std::lock_guard lock(impl_->mutex);
        return impl_->references.size();
    } catch (...) {
        return 0;
    }
}

size_t AndroidJniReferenceTable::globalReferenceCount() const noexcept {
    if (!impl_) return 0;
    try {
        std::lock_guard lock(impl_->mutex);
        return impl_->globalReferences;
    } catch (...) {
        return 0;
    }
}

}  // namespace mosaic::android
