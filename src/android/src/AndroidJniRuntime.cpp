/*
 * Mosaic — minimal Android JNI 1.6 runtime bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: ABI-shaped JavaVM/JNIEnv callback tables for JNI_OnLoad,
 *         RegisterNatives and bounded local/global reference capabilities.
 * AOSP reference: platform/libnativehelper/include_jni/jni.h.
 * Changelog:
 * - 2026-09-01: centralize local/global class/object reference capabilities.
 * - 2026-09-01: harden capability publication, allocation rollback and lock ordering.
 * - 2026-09-01: initial JNI invocation/environment callback implementation.
 */
#include <mosaic/android/AndroidJniRuntime.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mosaic::android {
namespace {

constexpr size_t kJniEnvironmentFunctionCount = 233;
constexpr size_t kJniVmFunctionCount = 8;
constexpr size_t kJniNativeMethodRecordSize = 24;
constexpr size_t kMaximumAttachedThreads = 1'024;
constexpr size_t kMaximumPublishedJniHandles = 4'096;
constexpr size_t kMaximumClassNameBytes = 1'024;
constexpr size_t kMaximumNativeNameBytes = 512;
constexpr size_t kMaximumNativeSignatureBytes = 2'048;

// JNI 1.6 function-table slots from AOSP include_jni/jni.h. Unsupported slots
// deliberately remain null until the corresponding semantic service exists.
constexpr size_t kEnvGetVersion = 4;
constexpr size_t kEnvFindClass = 6;
constexpr size_t kEnvExceptionOccurred = 15;
constexpr size_t kEnvExceptionClear = 17;
constexpr size_t kEnvNewGlobalRef = 21;
constexpr size_t kEnvDeleteGlobalRef = 22;
constexpr size_t kEnvDeleteLocalRef = 23;
constexpr size_t kEnvIsSameObject = 24;
constexpr size_t kEnvNewLocalRef = 25;
constexpr size_t kEnvRegisterNatives = 215;
constexpr size_t kEnvUnregisterNatives = 216;
constexpr size_t kEnvGetJavaVM = 219;
constexpr size_t kEnvExceptionCheck = 228;

constexpr size_t kVmDestroyJavaVM = 3;
constexpr size_t kVmAttachCurrentThread = 4;
constexpr size_t kVmDetachCurrentThread = 5;
constexpr size_t kVmGetEnv = 6;
constexpr size_t kVmAttachCurrentThreadAsDaemon = 7;

std::mutex& handleRegistryMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

std::unordered_map<uint64_t, std::weak_ptr<AndroidJniRuntime>>& handleRegistry() {
    static auto* registry =
        new std::unordered_map<uint64_t, std::weak_ptr<AndroidJniRuntime>>;
    return *registry;
}

core::Status registerRuntimeHandle(
    uint64_t address,
    const std::shared_ptr<AndroidJniRuntime>& runtime) {
    if (address == 0 || !runtime) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "JNI capability publication received invalid handle/runtime");
    }
    try {
        std::lock_guard lock(handleRegistryMutex());
        auto& registry = handleRegistry();
        for (auto iterator = registry.begin(); iterator != registry.end();) {
            if (iterator->second.expired()) {
                iterator = registry.erase(iterator);
            } else {
                ++iterator;
            }
        }
        if (registry.find(address) == registry.end() &&
            registry.size() >= kMaximumPublishedJniHandles) {
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "JNI published-handle registry is full");
        }
        registry.insert_or_assign(address, runtime);
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI capability publication allocation failed");
    }
}

void unregisterRuntimeHandle(uint64_t address) noexcept {
    try {
        std::lock_guard lock(handleRegistryMutex());
        handleRegistry().erase(address);
    } catch (...) {
        // Teardown must never throw across the runtime boundary.
    }
}

std::shared_ptr<AndroidJniRuntime> runtimeForHandle(uint64_t address) noexcept {
    try {
        std::lock_guard lock(handleRegistryMutex());
        auto& registry = handleRegistry();
        const auto iterator = registry.find(address);
        if (iterator == registry.end()) return {};
        auto runtime = iterator->second.lock();
        if (!runtime) registry.erase(iterator);
        return runtime;
    } catch (...) {
        return {};
    }
}

template <typename Function>
void* functionAddress(Function function) noexcept {
    static_assert(sizeof(Function) == sizeof(void*));
    void* address = nullptr;
    std::memcpy(&address, &function, sizeof(address));
    return address;
}

uint64_t pointerValue(const void* pointer) noexcept {
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(pointer));
}

uint64_t readWord(const uint8_t* bytes) noexcept {
    uint64_t value = 0;
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool addMultiplyWouldOverflow(uint64_t base, uint64_t count, uint64_t stride) noexcept {
    return count != 0 &&
        (stride > std::numeric_limits<uint64_t>::max() / count ||
         base > std::numeric_limits<uint64_t>::max() - count * stride);
}

bool frameworkClassName(std::string_view name) noexcept {
    return name.starts_with("java/") || name.starts_with("javax/") ||
           name.starts_with("android/") || name.starts_with("dalvik/") ||
           name.starts_with("kotlin/");
}

core::Status normalizeJniClassName(std::string_view jniName,
                                   std::string& descriptor) {
    descriptor.clear();
    if (jniName.empty() || jniName.size() > kMaximumClassNameBytes ||
        jniName.find('\0') != std::string_view::npos) {
        return core::Status::error(core::StatusCode::InvalidFormat,
                                   "JNI FindClass name is invalid");
    }
    try {
        if (jniName.front() == '[') {
            descriptor.assign(jniName);
        } else if (jniName.front() == 'L' && jniName.back() == ';') {
            descriptor.assign(jniName);
        } else {
            descriptor.reserve(jniName.size() + 2);
            descriptor.push_back('L');
            descriptor.append(jniName);
            descriptor.push_back(';');
        }
        std::replace(descriptor.begin(), descriptor.end(), '.', '/');
        return core::Status::ok();
    } catch (const std::bad_alloc&) {
        descriptor.clear();
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "JNI FindClass descriptor allocation failed");
    }
}

}  // namespace

struct AndroidJniRuntime::Impl {
    struct VmHandle { void* functions = nullptr; };

    struct EnvHandle {
        void* functions = nullptr;
        std::thread::id ownerThread;
        bool pendingException = false;
    };

    std::shared_ptr<AndroidExecutionContext> execution;
    std::shared_ptr<AndroidNativeLoadedNamespace> nativeNamespace;
    std::shared_ptr<AndroidNativeMemoryAccess> memory;
    std::shared_ptr<AndroidJniRegistry> registry;
    std::shared_ptr<AndroidJniReferenceTable> references;
    AndroidObjectHandle exceptionObject = 0;

    std::array<void*, kJniEnvironmentFunctionCount> envFunctions{};
    std::array<void*, kJniVmFunctionCount> vmFunctions{};
    VmHandle vm;

    std::mutex stateMutex;
    std::unordered_map<std::thread::id, std::unique_ptr<EnvHandle>> environments;
    std::unordered_map<uint64_t, EnvHandle*> environmentsByAddress;

    Impl(std::shared_ptr<AndroidExecutionContext> executionValue,
         std::shared_ptr<AndroidNativeLoadedNamespace> namespaceValue,
         std::shared_ptr<AndroidNativeMemoryAccess> memoryValue,
         std::shared_ptr<AndroidJniRegistry> registryValue,
         std::shared_ptr<AndroidJniReferenceTable> referenceValue,
         AndroidObjectHandle exceptionObjectValue)
        : execution(std::move(executionValue)),
          nativeNamespace(std::move(namespaceValue)),
          memory(std::move(memoryValue)),
          registry(std::move(registryValue)),
          references(std::move(referenceValue)),
          exceptionObject(exceptionObjectValue) {}

    void installTables() {
        envFunctions.fill(nullptr);
        vmFunctions.fill(nullptr);

        envFunctions[kEnvGetVersion] = functionAddress(&Impl::jniGetVersion);
        envFunctions[kEnvFindClass] = functionAddress(&Impl::jniFindClass);
        envFunctions[kEnvExceptionOccurred] = functionAddress(&Impl::jniExceptionOccurred);
        envFunctions[kEnvExceptionClear] = functionAddress(&Impl::jniExceptionClear);
        envFunctions[kEnvNewGlobalRef] = functionAddress(&Impl::jniNewGlobalRef);
        envFunctions[kEnvDeleteGlobalRef] = functionAddress(&Impl::jniDeleteGlobalRef);
        envFunctions[kEnvDeleteLocalRef] = functionAddress(&Impl::jniDeleteLocalRef);
        envFunctions[kEnvIsSameObject] = functionAddress(&Impl::jniIsSameObject);
        envFunctions[kEnvNewLocalRef] = functionAddress(&Impl::jniNewLocalRef);
        envFunctions[kEnvRegisterNatives] = functionAddress(&Impl::jniRegisterNatives);
        envFunctions[kEnvUnregisterNatives] = functionAddress(&Impl::jniUnregisterNatives);
        envFunctions[kEnvGetJavaVM] = functionAddress(&Impl::jniGetJavaVM);
        envFunctions[kEnvExceptionCheck] = functionAddress(&Impl::jniExceptionCheck);

        vmFunctions[kVmDestroyJavaVM] = functionAddress(&Impl::jniDestroyJavaVM);
        vmFunctions[kVmAttachCurrentThread] = functionAddress(&Impl::jniAttachCurrentThread);
        vmFunctions[kVmDetachCurrentThread] = functionAddress(&Impl::jniDetachCurrentThread);
        vmFunctions[kVmGetEnv] = functionAddress(&Impl::jniGetEnv);
        vmFunctions[kVmAttachCurrentThreadAsDaemon] =
            functionAddress(&Impl::jniAttachCurrentThreadAsDaemon);
        vm.functions = static_cast<void*>(vmFunctions.data());
    }

    uint64_t vmAddress() noexcept { return pointerValue(&vm); }

    core::Status writePointer(uint64_t guestAddress, uint64_t value) {
        if (guestAddress == 0) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "JNI output pointer is null");
        }
        std::array<uint8_t, sizeof(uint64_t)> bytes{};
        std::memcpy(bytes.data(), &value, sizeof(value));
        return memory->write(guestAddress, std::span<const uint8_t>(bytes));
    }

    EnvHandle* currentEnvironment() {
        std::lock_guard lock(stateMutex);
        const auto iterator = environments.find(std::this_thread::get_id());
        return iterator == environments.end() ? nullptr : iterator->second.get();
    }

    bool validEnvironmentAddress(uint64_t address) {
        std::lock_guard lock(stateMutex);
        const auto iterator = environmentsByAddress.find(address);
        return iterator != environmentsByAddress.end() && iterator->second != nullptr &&
               iterator->second->ownerThread == std::this_thread::get_id();
    }

    void setException(uint64_t envAddress, bool value) {
        std::lock_guard lock(stateMutex);
        const auto iterator = environmentsByAddress.find(envAddress);
        if (iterator != environmentsByAddress.end() && iterator->second != nullptr &&
            iterator->second->ownerThread == std::this_thread::get_id()) {
            iterator->second->pendingException = value;
        }
    }

    bool exceptionPending(uint64_t envAddress) {
        std::lock_guard lock(stateMutex);
        const auto iterator = environmentsByAddress.find(envAddress);
        return iterator != environmentsByAddress.end() && iterator->second != nullptr &&
               iterator->second->ownerThread == std::this_thread::get_id() &&
               iterator->second->pendingException;
    }

    core::Status attach(const std::shared_ptr<AndroidJniRuntime>& runtime,
                        uint64_t& envAddress) {
        envAddress = 0;
        const auto thread = std::this_thread::get_id();
        uint64_t address = 0;
        {
            std::lock_guard lock(stateMutex);
            const auto existing = environments.find(thread);
            if (existing != environments.end()) {
                envAddress = pointerValue(existing->second.get());
                return core::Status::ok();
            }
            if (environments.size() >= kMaximumAttachedThreads) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "JNI attached-thread limit exceeded");
            }
            try {
                environments.reserve(environments.size() + 1);
                environmentsByAddress.reserve(environmentsByAddress.size() + 1);
                auto environment = std::make_unique<EnvHandle>();
                environment->functions = static_cast<void*>(envFunctions.data());
                environment->ownerThread = thread;
                address = pointerValue(environment.get());
                EnvHandle* raw = environment.get();
                const auto [threadIterator, threadInserted] =
                    environments.emplace(thread, std::move(environment));
                if (!threadInserted) {
                    return core::Status::error(core::StatusCode::IntegrityFailure,
                                               "JNI thread environment unexpectedly already exists");
                }
                try {
                    const auto [addressIterator, addressInserted] =
                        environmentsByAddress.emplace(address, raw);
                    (void)addressIterator;
                    if (!addressInserted) {
                        environments.erase(threadIterator);
                        return core::Status::error(core::StatusCode::IntegrityFailure,
                                                   "JNI environment address capability collided");
                    }
                } catch (...) {
                    environments.erase(threadIterator);
                    throw;
                }
            } catch (const std::bad_alloc&) {
                return core::Status::error(core::StatusCode::ResourceExhausted,
                                           "JNI environment allocation failed");
            }
        }

        auto status = registerRuntimeHandle(address, runtime);
        if (!status) {
            std::lock_guard lock(stateMutex);
            environmentsByAddress.erase(address);
            environments.erase(thread);
            return status;
        }
        envAddress = address;
        return core::Status::ok();
    }

    core::Status detach() {
        const auto thread = std::this_thread::get_id();
        uint64_t address = 0;
        {
            std::lock_guard lock(stateMutex);
            const auto iterator = environments.find(thread);
            if (iterator == environments.end()) {
                return core::Status::error(core::StatusCode::NotFound,
                                           "JNI current thread is not attached");
            }
            address = pointerValue(iterator->second.get());
            environmentsByAddress.erase(address);
            environments.erase(iterator);
        }
        references->releaseLocalsForThread(thread);
        unregisterRuntimeHandle(address);
        return core::Status::ok();
    }

    core::Status decodeNativeMethods(
        uint64_t methodsAddress,
        int32_t methodCount,
        std::vector<AndroidJniNativeMethodRegistration>& out) {
        out.clear();
        if (methodsAddress == 0 || methodCount <= 0 || methodCount > 4096) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "JNI RegisterNatives method array/count is invalid");
        }
        if (addMultiplyWouldOverflow(methodsAddress,
                                     static_cast<uint64_t>(methodCount),
                                     kJniNativeMethodRecordSize)) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "JNI RegisterNatives method array overflows address space");
        }
        try {
            out.reserve(static_cast<size_t>(methodCount));
            for (int32_t index = 0; index < methodCount; ++index) {
                const uint64_t recordAddress = methodsAddress +
                    static_cast<uint64_t>(index) * kJniNativeMethodRecordSize;
                std::array<uint8_t, kJniNativeMethodRecordSize> record{};
                auto status = memory->read(recordAddress, std::span<uint8_t>(record));
                if (!status) return status;
                const uint64_t nameAddress = readWord(record.data());
                const uint64_t signatureAddress = readWord(record.data() + 8);
                const uint64_t functionAddressValue = readWord(record.data() + 16);

                AndroidJniNativeMethodRegistration registration;
                status = memory->readCString(nameAddress, kMaximumNativeNameBytes,
                                             registration.name);
                if (!status) return status;
                status = memory->readCString(signatureAddress, kMaximumNativeSignatureBytes,
                                             registration.signature);
                if (!status) return status;
                registration.functionAddress = functionAddressValue;
                out.push_back(std::move(registration));
            }
        } catch (const std::bad_alloc&) {
            out.clear();
            return core::Status::error(core::StatusCode::ResourceExhausted,
                                       "JNI RegisterNatives decode allocation failed");
        }
        return core::Status::ok();
    }

    static std::shared_ptr<AndroidJniRuntime> runtimeFrom(void* handle) {
        return runtimeForHandle(pointerValue(handle));
    }

    static int32_t jniGetVersion(void* env) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) return 0;
        return kAndroidJniVersion16;
    }

    static void* jniFindClass(void* env, const char* guestName) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) return nullptr;
        std::string name;
        auto status = runtime->impl_->memory->readCString(pointerValue(guestName),
                                                          kMaximumClassNameBytes, name);
        if (!status) {
            runtime->impl_->setException(pointerValue(env), true);
            return nullptr;
        }
        uint64_t handle = 0;
        status = runtime->findClass(name, handle);
        if (!status) {
            runtime->impl_->setException(pointerValue(env), true);
            return nullptr;
        }
        return reinterpret_cast<void*>(static_cast<uintptr_t>(handle));
    }

    static void* jniExceptionOccurred(void* env) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env)) ||
            !runtime->impl_->exceptionPending(pointerValue(env))) {
            return nullptr;
        }
        uint64_t reference = 0;
        const auto status = runtime->makeLocalObjectReference(
            runtime->impl_->exceptionObject, reference);
        if (!status) return nullptr;
        return reinterpret_cast<void*>(static_cast<uintptr_t>(reference));
    }

    static void jniExceptionClear(void* env) {
        auto runtime = runtimeFrom(env);
        if (runtime) runtime->impl_->setException(pointerValue(env), false);
    }

    static uint8_t jniExceptionCheck(void* env) {
        auto runtime = runtimeFrom(env);
        return runtime && runtime->impl_->exceptionPending(pointerValue(env)) ? 1u : 0u;
    }

    static void* jniNewGlobalRef(void* env, void* object) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) return nullptr;
        uint64_t reference = 0;
        const auto status = runtime->impl_->references->duplicate(
            pointerValue(object), AndroidJniReferenceStrength::Global, reference);
        if (!status) {
            runtime->impl_->setException(pointerValue(env), true);
            return nullptr;
        }
        return reinterpret_cast<void*>(static_cast<uintptr_t>(reference));
    }

    static void jniDeleteGlobalRef(void* env, void* object) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) return;
        const auto status = runtime->impl_->references->release(
            pointerValue(object), AndroidJniReferenceStrength::Global);
        if (!status && pointerValue(object) != 0) {
            runtime->impl_->setException(pointerValue(env), true);
        }
    }

    static void jniDeleteLocalRef(void* env, void* object) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) return;
        const auto status = runtime->impl_->references->release(
            pointerValue(object), AndroidJniReferenceStrength::Local);
        if (!status && pointerValue(object) != 0) {
            runtime->impl_->setException(pointerValue(env), true);
        }
    }

    static uint8_t jniIsSameObject(void* env, void* lhs, void* rhs) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) return 0;
        bool same = false;
        const auto status = runtime->impl_->references->sameObject(
            pointerValue(lhs), pointerValue(rhs), same);
        if (!status) {
            runtime->impl_->setException(pointerValue(env), true);
            return 0;
        }
        return same ? 1u : 0u;
    }

    static void* jniNewLocalRef(void* env, void* object) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) return nullptr;
        uint64_t reference = 0;
        const auto status = runtime->impl_->references->duplicate(
            pointerValue(object), AndroidJniReferenceStrength::Local, reference);
        if (!status) {
            runtime->impl_->setException(pointerValue(env), true);
            return nullptr;
        }
        return reinterpret_cast<void*>(static_cast<uintptr_t>(reference));
    }

    static int32_t jniRegisterNatives(void* env,
                                      void* clazz,
                                      const void* methods,
                                      int32_t count) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) {
            return kAndroidJniErr;
        }
        const auto status = runtime->registerNativesFromGuest(
            pointerValue(clazz), pointerValue(methods), count);
        if (!status) runtime->impl_->setException(pointerValue(env), true);
        return status ? kAndroidJniOk : kAndroidJniErr;
    }

    static int32_t jniUnregisterNatives(void* env, void* clazz) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) {
            return kAndroidJniErr;
        }
        const auto status = runtime->unregisterNatives(pointerValue(clazz));
        if (!status) runtime->impl_->setException(pointerValue(env), true);
        return status ? kAndroidJniOk : kAndroidJniErr;
    }

    static int32_t jniGetJavaVM(void* env, void** vmOut) {
        auto runtime = runtimeFrom(env);
        if (!runtime || !runtime->impl_->validEnvironmentAddress(pointerValue(env))) {
            return kAndroidJniErr;
        }
        const auto status = runtime->impl_->writePointer(pointerValue(vmOut),
                                                         runtime->javaVmAddress());
        if (!status) runtime->impl_->setException(pointerValue(env), true);
        return status ? kAndroidJniOk : kAndroidJniErr;
    }

    static int32_t jniDestroyJavaVM(void*) { return kAndroidJniErr; }

    static int32_t jniAttachCurrentThread(void* vm, void** envOut, void*) {
        auto runtime = runtimeFrom(vm);
        if (!runtime) return kAndroidJniErr;
        uint64_t envAddress = 0;
        auto status = runtime->attachCurrentThread(envAddress);
        if (!status) return kAndroidJniErr;
        status = runtime->impl_->writePointer(pointerValue(envOut), envAddress);
        return status ? kAndroidJniOk : kAndroidJniErr;
    }

    static int32_t jniDetachCurrentThread(void* vm) {
        auto runtime = runtimeFrom(vm);
        if (!runtime) return kAndroidJniErr;
        const auto status = runtime->detachCurrentThread();
        return status ? kAndroidJniOk : kAndroidJniErr;
    }

    static int32_t jniGetEnv(void* vm, void** envOut, int32_t version) {
        auto runtime = runtimeFrom(vm);
        if (!runtime) return kAndroidJniErr;
        if (!isSupportedAndroidJniVersion(version)) return kAndroidJniEVersion;
        EnvHandle* environment = runtime->impl_->currentEnvironment();
        if (environment == nullptr) return kAndroidJniDetached;
        const auto status = runtime->impl_->writePointer(pointerValue(envOut),
                                                         pointerValue(environment));
        return status ? kAndroidJniOk : kAndroidJniErr;
    }

    static int32_t jniAttachCurrentThreadAsDaemon(void* vm, void** envOut, void* args) {
        return jniAttachCurrentThread(vm, envOut, args);
    }
};

AndroidJniRuntime::AndroidJniRuntime(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}

AndroidJniRuntime::~AndroidJniRuntime() {
    if (!impl_) return;
    unregisterRuntimeHandle(impl_->vmAddress());

    decltype(impl_->environments) environments;
    decltype(impl_->environmentsByAddress) environmentsByAddress;
    {
        std::lock_guard lock(impl_->stateMutex);
        environments.swap(impl_->environments);
        environmentsByAddress.swap(impl_->environmentsByAddress);
    }
    for (const auto& [address, environment] : environmentsByAddress) {
        (void)environment;
        unregisterRuntimeHandle(address);
    }
    // Local references belong to native threads; runtime teardown destroys the
    // entire table, including any global capabilities still owned by guest code.
}

core::Status AndroidJniRuntime::create(
    std::shared_ptr<AndroidExecutionContext> execution,
    std::shared_ptr<AndroidNativeLoadedNamespace> nativeNamespace,
    std::shared_ptr<AndroidNativeMemoryAccess> memoryAccess,
    std::shared_ptr<AndroidJniRuntime>& out) {
    out.reset();
    if (!execution || !nativeNamespace || !memoryAccess) {
        return core::Status::error(core::StatusCode::InvalidArgument,
                                   "Android JNI runtime requires execution, namespace and memory owners");
    }

    std::shared_ptr<AndroidJniRegistry> registry;
    auto status = AndroidJniRegistry::create(execution, nativeNamespace, registry);
    if (!status) return status;

    std::shared_ptr<AndroidJniReferenceTable> references;
    status = AndroidJniReferenceTable::create(execution, references);
    if (!status) return status;

    AndroidObjectHandle exceptionObject = 0;
    status = execution->allocateObject("Ljava/lang/Throwable;", exceptionObject);
    if (!status) return status;

    try {
        auto impl = std::make_unique<Impl>(std::move(execution), std::move(nativeNamespace),
                                          std::move(memoryAccess), std::move(registry),
                                          std::move(references), exceptionObject);
        impl->installTables();
        out = std::shared_ptr<AndroidJniRuntime>(new AndroidJniRuntime(std::move(impl)));
    } catch (const std::bad_alloc&) {
        out.reset();
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Android JNI runtime allocation failed");
    }

    status = registerRuntimeHandle(out->javaVmAddress(), out);
    if (!status) {
        out.reset();
        return status;
    }
    return core::Status::ok();
}

uint64_t AndroidJniRuntime::javaVmAddress() const noexcept {
    return impl_ ? impl_->vmAddress() : 0;
}

core::Status AndroidJniRuntime::attachCurrentThread(uint64_t& envAddress) {
    if (!impl_) {
        envAddress = 0;
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android JNI runtime is detached");
    }
    return impl_->attach(shared_from_this(), envAddress);
}

core::Status AndroidJniRuntime::detachCurrentThread() {
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android JNI runtime is detached");
    }
    return impl_->detach();
}

core::Status AndroidJniRuntime::invokeOnLoad(size_t libraryIndex,
                                             AndroidNativeCallGate& callGate,
                                             AndroidJniOnLoadResult& out) {
    out = {};
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android JNI runtime is detached");
    }
    uint64_t envAddress = 0;
    auto status = attachCurrentThread(envAddress);
    if (!status) return status;
    (void)envAddress;
    const auto images = impl_->nativeNamespace->symbolViews();
    return invokeAndroidJniOnLoad(impl_->nativeNamespace->plan, images, libraryIndex,
                                  javaVmAddress(), callGate, out);
}

std::shared_ptr<AndroidJniRegistry> AndroidJniRuntime::registry() const noexcept {
    return impl_ ? impl_->registry : nullptr;
}

std::shared_ptr<AndroidJniReferenceTable> AndroidJniRuntime::references() const noexcept {
    return impl_ ? impl_->references : nullptr;
}

core::Status AndroidJniRuntime::findClass(std::string_view jniName,
                                          uint64_t& classHandle) {
    classHandle = 0;
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android JNI runtime is detached");
    }
    if (impl_->currentEnvironment() == nullptr) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "JNI FindClass requires an attached native thread");
    }

    std::string descriptor;
    auto status = normalizeJniClassName(jniName, descriptor);
    if (!status) return status;

    DexClassDefinition definition;
    status = impl_->execution->resolveApplicationClass(descriptor, definition);
    if (!status && status.code != core::StatusCode::NotFound) return status;
    if (!status && !frameworkClassName(jniName)) return status;

    return impl_->references->makeClass(descriptor,
                                        AndroidJniReferenceStrength::Local,
                                        classHandle);
}

core::Status AndroidJniRuntime::makeLocalObjectReference(AndroidObjectHandle object,
                                                         uint64_t& reference) {
    reference = 0;
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android JNI runtime is detached");
    }
    if (impl_->currentEnvironment() == nullptr) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "JNI object reference requires an attached native thread");
    }
    return impl_->references->makeObject(object,
                                         AndroidJniReferenceStrength::Local,
                                         reference);
}

core::Status AndroidJniRuntime::resolveObjectReference(uint64_t reference,
                                                       AndroidObjectHandle& object) const {
    object = 0;
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android JNI runtime is detached");
    }
    return impl_->references->resolveObject(reference, object);
}

core::Status AndroidJniRuntime::registerNativesFromGuest(uint64_t classHandle,
                                                         uint64_t methodsAddress,
                                                         int32_t methodCount) {
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android JNI runtime is detached");
    }
    std::string classDescriptor;
    auto status = impl_->references->resolveClass(classHandle, classDescriptor);
    if (!status) return status;

    std::vector<AndroidJniNativeMethodRegistration> registrations;
    status = impl_->decodeNativeMethods(methodsAddress, methodCount, registrations);
    if (!status) return status;
    return impl_->registry->registerNatives(classDescriptor, registrations);
}

core::Status AndroidJniRuntime::unregisterNatives(uint64_t classHandle) {
    if (!impl_) {
        return core::Status::error(core::StatusCode::IntegrityFailure,
                                   "Android JNI runtime is detached");
    }
    std::string classDescriptor;
    auto status = impl_->references->resolveClass(classHandle, classDescriptor);
    if (!status) return status;
    return impl_->registry->unregisterNatives(classDescriptor);
}

}  // namespace mosaic::android
