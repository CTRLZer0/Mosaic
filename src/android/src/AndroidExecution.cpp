/*
 * Mosaic — Android interpreted execution context implementation.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: package-scoped DEX loading, recursive interpreted calls and Android
 *         framework semantics backed by Mosaic rather than a parallel VM.
 * Changelog:
 * - 2026-09-01: delegate ACC_NATIVE methods through the runtime-neutral invoker.
 * - 2026-08-31: route SurfaceView/SurfaceHolder/Surface to AndroidNativeWindow.
 * - 2026-08-31: use validated DEX pool caches in interpreter hot dispatch paths.
 * - 2026-08-31: add delegated String/new-instance and basic Activity/TextView semantics.
 * - 2026-08-31: initial app call stack and Activity framework dispatch.
 */
#include <mosaic/android/AndroidExecution.h>

#include <mosaic/android/AndroidNativeMethodInvoker.h>
#include <mosaic/android/AndroidPlatformBackend.h>
#include <mosaic/android/ApkPackage.h>
#include <mosaic/android/DexFile.h>
#include <mosaic/android/DexPool.h>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <string>
#include <utility>

namespace mosaic::android {
namespace {

constexpr size_t kMaximumDexBytes = 256u * 1024u * 1024u;
constexpr uint32_t kMaximumHierarchyDepth = 256;
constexpr uint32_t kAccNative = 0x0100u;
constexpr uint32_t kAccAbstract = 0x0400u;

core::Status invalid(std::string_view message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(std::string_view message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

bool isObjectDescriptor(std::string_view descriptor) noexcept {
    return descriptor.size() >= 3 && descriptor.front() == 'L' &&
           descriptor.back() == ';' && descriptor.find('\0') == std::string_view::npos;
}

bool isFrameworkDescriptor(std::string_view descriptor) noexcept {
    return descriptor.starts_with("Landroid/") || descriptor.starts_with("Ljava/") ||
           descriptor.starts_with("Ljavax/");
}

AndroidObjectKind kindForDescriptor(std::string_view descriptor) noexcept {
    if (descriptor == "Ljava/lang/String;") return AndroidObjectKind::String;
    if (descriptor == "Landroid/widget/TextView;") return AndroidObjectKind::TextView;
    if (descriptor == "Landroid/view/SurfaceView;") return AndroidObjectKind::SurfaceView;
    if (descriptor == "Landroid/view/SurfaceHolder;") return AndroidObjectKind::SurfaceHolder;
    if (descriptor == "Landroid/view/Surface;") return AndroidObjectKind::Surface;
    if (descriptor == "Landroid/view/View;") return AndroidObjectKind::View;
    if (descriptor == "Landroid/app/Activity;") return AndroidObjectKind::Activity;
    return AndroidObjectKind::Generic;
}

bool isViewKind(AndroidObjectKind kind) noexcept {
    return kind == AndroidObjectKind::View || kind == AndroidObjectKind::TextView ||
           kind == AndroidObjectKind::SurfaceView;
}

std::string methodIdentity(const DexMethodReference& reference) {
    std::string identity;
    identity.reserve(reference.classDescriptor.size() + reference.name.size() +
                     reference.prototypeDescriptor.size() + 2);
    identity.append(reference.classDescriptor);
    identity.append("->");
    identity.append(reference.name);
    identity.append(reference.prototypeDescriptor);
    return identity;
}

}  // namespace

class AndroidExecutionContext::MethodDelegate final : public DexInterpreterDelegate {
public:
    MethodDelegate(AndroidExecutionContext& context,
                   const LoadedDex& callerDex,
                   uint32_t depth) noexcept
        : context_(context), callerDex_(callerDex), depth_(depth) {}

    core::Status invoke(const DexInvokeRequest& request,
                        DexResult& result) override {
        return context_.dispatchInvoke(callerDex_, request, depth_ + 1, result);
    }

    core::Status loadString(const DexStringRequest& request,
                            DexRegister& result) override {
        AndroidObjectHandle handle = 0;
        auto status = context_.cachedStringObject(callerDex_, request.stringIndex, handle);
        if (!status) return status;
        result = handle;
        return core::Status::ok();
    }

    core::Status newInstance(const DexTypeRequest& request,
                             DexRegister& result) override {
        std::string descriptor;
        auto status = context_.cachedTypeDescriptor(callerDex_, request.typeIndex, descriptor);
        if (!status) return status;
        AndroidObjectHandle handle = 0;
        status = context_.allocateObject(descriptor, handle);
        if (!status) return status;
        result = handle;
        return core::Status::ok();
    }

private:
    AndroidExecutionContext& context_;
    const LoadedDex& callerDex_;
    uint32_t depth_ = 0;
};

core::Status AndroidExecutionContext::create(AndroidExecutionConfig config,
                                             AndroidPlatformBackend* backend,
                                             std::shared_ptr<AndroidExecutionContext>& out) {
    out.reset();
    if (config.apkPath.empty()) return invalid("Android execution APK path is empty");
    if (config.dexEntries.empty()) return invalid("Android execution context has no DEX entries");
    if (config.maximumCallDepth == 0 || config.maximumCallDepth > 4096) {
        return invalid("Android execution call-depth limit is invalid");
    }
    if (config.maximumStepsPerMethod == 0) {
        return invalid("Android execution step limit must be non-zero");
    }
    if (config.maximumObjects == 0 || config.maximumObjects > 16u * 1024u * 1024u) {
        return invalid("Android execution object limit is invalid");
    }

    auto context = std::make_shared<AndroidExecutionContext>();
    context->config_ = std::move(config);
    context->backend_ = backend;
    context->dexFiles_.reserve(context->config_.dexEntries.size());

    for (const auto& entry : context->config_.dexEntries) {
        if (entry.empty()) return invalid("Android execution DEX entry name is empty");
        if (context->dexByName(entry) != nullptr) {
            return invalid("Android execution DEX entry list contains a duplicate");
        }

        LoadedDex loaded;
        loaded.entryName = entry;
        auto status = readApkEntry(context->config_.apkPath, entry,
                                   kMaximumDexBytes, loaded.bytes);
        if (!status) {
            return core::Status::error(status.code,
                std::string("Android execution could not load ") + entry + ": " + status.message);
        }

        DexFileInfo info;
        status = inspectDex(loaded.bytes, info);
        if (!status) {
            return core::Status::error(status.code,
                std::string("Android execution rejected ") + entry + ": " + status.message);
        }
        context->dexFiles_.push_back(std::move(loaded));
    }

    out = std::move(context);
    return core::Status::ok();
}

core::Status AndroidExecutionContext::allocateObject(std::string_view classDescriptor,
                                                     AndroidObjectHandle& out) {
    out = 0;
    if (!isObjectDescriptor(classDescriptor)) {
        return invalid("Android object allocation requires an object type descriptor");
    }
    if (objects_.size() >= config_.maximumObjects ||
        objects_.size() >= static_cast<size_t>(std::numeric_limits<AndroidObjectHandle>::max() - 1u)) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android execution object table is exhausted");
    }

    AndroidObjectInfo object;
    object.handle = static_cast<AndroidObjectHandle>(objects_.size() + 1u);
    object.kind = kindForDescriptor(classDescriptor);
    object.classDescriptor.assign(classDescriptor);
    objects_.push_back(std::move(object));
    out = objects_.back().handle;
    return core::Status::ok();
}

core::Status AndroidExecutionContext::internString(std::string value,
                                                   AndroidObjectHandle& out) {
    const auto existing = internedStrings_.find(value);
    if (existing != internedStrings_.end()) {
        out = existing->second;
        return core::Status::ok();
    }

    AndroidObjectHandle handle = 0;
    auto status = allocateObject("Ljava/lang/String;", handle);
    if (!status) return status;
    auto* objectInfo = mutableObject(handle);
    if (objectInfo == nullptr) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android string allocation lost object handle");
    }
    objectInfo->kind = AndroidObjectKind::String;
    objectInfo->stringValue = value;
    internedStrings_.emplace(std::move(value), handle);
    out = handle;
    return core::Status::ok();
}

core::Status AndroidExecutionContext::cachedMethodReference(const LoadedDex& dex,
                                                            uint32_t methodIndex,
                                                            DexMethodReference& out) {
    const auto cached = dex.methodReferences.find(methodIndex);
    if (cached != dex.methodReferences.end()) {
        out = cached->second;
        return core::Status::ok();
    }
    DexMethodReference resolved;
    auto status = resolveDexMethodReference(dex.bytes, methodIndex, resolved);
    if (!status) return status;
    dex.methodReferences.emplace(methodIndex, resolved);
    out = std::move(resolved);
    return core::Status::ok();
}

core::Status AndroidExecutionContext::cachedTypeDescriptor(const LoadedDex& dex,
                                                           uint32_t typeIndex,
                                                           std::string& out) {
    const auto cached = dex.typeDescriptors.find(typeIndex);
    if (cached != dex.typeDescriptors.end()) {
        out = cached->second;
        return core::Status::ok();
    }
    std::string resolved;
    auto status = resolveDexTypeDescriptor(dex.bytes, typeIndex, resolved);
    if (!status) return status;
    dex.typeDescriptors.emplace(typeIndex, resolved);
    out = std::move(resolved);
    return core::Status::ok();
}

core::Status AndroidExecutionContext::cachedStringObject(const LoadedDex& dex,
                                                         uint32_t stringIndex,
                                                         AndroidObjectHandle& out) {
    const auto cached = dex.stringObjects.find(stringIndex);
    if (cached != dex.stringObjects.end()) {
        out = cached->second;
        return core::Status::ok();
    }
    std::string value;
    auto status = resolveDexString(dex.bytes, stringIndex, value);
    if (!status) return status;
    AndroidObjectHandle handle = 0;
    status = internString(std::move(value), handle);
    if (!status) return status;
    dex.stringObjects.emplace(stringIndex, handle);
    out = handle;
    return core::Status::ok();
}

const AndroidObjectInfo* AndroidExecutionContext::object(AndroidObjectHandle handle) const noexcept {
    if (handle == 0) return nullptr;
    const size_t index = static_cast<size_t>(handle - 1u);
    return index < objects_.size() ? &objects_[index] : nullptr;
}

AndroidObjectInfo* AndroidExecutionContext::mutableObject(AndroidObjectHandle handle) noexcept {
    if (handle == 0) return nullptr;
    const size_t index = static_cast<size_t>(handle - 1u);
    return index < objects_.size() ? &objects_[index] : nullptr;
}

std::string_view AndroidExecutionContext::contentViewText() const noexcept {
    const auto* content = object(contentViewHandle_);
    return content == nullptr ? std::string_view{} : std::string_view(content->textValue);
}

const AndroidExecutionContext::LoadedDex* AndroidExecutionContext::dexByName(
    std::string_view entryName) const noexcept {
    const auto iterator = std::find_if(dexFiles_.begin(), dexFiles_.end(),
        [&](const LoadedDex& dex) { return dex.entryName == entryName; });
    return iterator == dexFiles_.end() ? nullptr : &*iterator;
}

core::Status AndroidExecutionContext::findAppClass(std::string_view classDescriptor,
                                                   const LoadedDex*& dex,
                                                   DexClassDefinition& definition) const {
    dex = nullptr;
    definition = {};
    for (const auto& candidate : dexFiles_) {
        auto status = findDexClassDefinition(candidate.bytes, classDescriptor, definition);
        if (status) {
            dex = &candidate;
            return core::Status::ok();
        }
        if (status.code != core::StatusCode::NotFound) return status;
    }
    return core::Status::error(core::StatusCode::NotFound,
                               "Android class is outside application DEX definitions");
}

core::Status AndroidExecutionContext::findAppMethod(std::string_view classDescriptor,
                                                    std::string_view name,
                                                    std::string_view prototype,
                                                    const LoadedDex*& dex,
                                                    DexMethodDefinition& method) const {
    dex = nullptr;
    method = {};
    for (const auto& candidate : dexFiles_) {
        auto status = findDexDefinedMethod(candidate.bytes, classDescriptor,
                                           name, prototype, method);
        if (status) {
            dex = &candidate;
            return core::Status::ok();
        }
        if (status.code != core::StatusCode::NotFound) return status;
    }
    return core::Status::error(core::StatusCode::NotFound,
                               "Android method is outside application DEX definitions");
}

core::Status AndroidExecutionContext::resolveVirtualTarget(
    AndroidObjectHandle receiver,
    std::string_view name,
    std::string_view prototype,
    const LoadedDex*& dex,
    DexMethodDefinition& method,
    std::string& frameworkClass) const {
    dex = nullptr;
    method = {};
    frameworkClass.clear();

    const auto* receiverObject = object(receiver);
    if (receiverObject == nullptr) {
        return invalid("Android virtual invoke receiver is null or invalid");
    }

    std::string current = receiverObject->classDescriptor;
    std::vector<std::string> visited;
    visited.reserve(16);

    for (uint32_t depth = 0; depth < kMaximumHierarchyDepth; ++depth) {
        if (std::find(visited.begin(), visited.end(), current) != visited.end()) {
            return invalid("Android application class hierarchy contains a cycle");
        }
        visited.push_back(current);

        auto methodStatus = findAppMethod(current, name, prototype, dex, method);
        if (methodStatus) return methodStatus;
        if (methodStatus.code != core::StatusCode::NotFound) return methodStatus;

        const LoadedDex* classDex = nullptr;
        DexClassDefinition klass;
        auto classStatus = findAppClass(current, classDex, klass);
        if (!classStatus) {
            if (classStatus.code != core::StatusCode::NotFound) return classStatus;
            frameworkClass = current;
            return core::Status::ok();
        }

        if (klass.superclassDescriptor.empty()) {
            frameworkClass = "Ljava/lang/Object;";
            return core::Status::ok();
        }
        current = klass.superclassDescriptor;
    }

    return unsupported("Android virtual dispatch exceeded class hierarchy limit");
}

core::Status AndroidExecutionContext::dispatchFramework(
    const DexMethodReference& reference,
    const DexInvokeRequest& request,
    DexResult& result) {
    result = {};

    if (reference.classDescriptor == "Landroid/app/Activity;" &&
        reference.name == "onCreate" &&
        reference.prototypeDescriptor == "(Landroid/os/Bundle;)V") {
        if (request.argumentWords.size() != 2 || request.argumentWords[0] == 0) {
            return invalid("Activity.onCreate requires receiver and Bundle word");
        }
        result.kind = DexValueKind::Void;
        return core::Status::ok();
    }

    if (reference.name == "<init>" && !request.argumentWords.empty()) {
        auto* receiver = mutableObject(request.argumentWords[0]);
        if (receiver == nullptr) return invalid("Android constructor receiver is invalid");

        if (reference.classDescriptor == "Landroid/widget/TextView;" &&
            reference.prototypeDescriptor == "(Landroid/content/Context;)V") {
            if (request.argumentWords.size() != 2 || request.argumentWords[1] == 0) {
                return invalid("TextView(Context) requires a non-null Context");
            }
            receiver->kind = AndroidObjectKind::TextView;
            receiver->contextHandle = request.argumentWords[1];
            result.kind = DexValueKind::Void;
            return core::Status::ok();
        }
        if (reference.classDescriptor == "Landroid/view/SurfaceView;" &&
            reference.prototypeDescriptor == "(Landroid/content/Context;)V") {
            if (request.argumentWords.size() != 2 || request.argumentWords[1] == 0) {
                return invalid("SurfaceView(Context) requires a non-null Context");
            }
            const auto* context = object(request.argumentWords[1]);
            if (context == nullptr || context->kind != AndroidObjectKind::Activity) {
                return invalid("SurfaceView(Context) currently requires an Activity Context");
            }
            receiver->kind = AndroidObjectKind::SurfaceView;
            receiver->contextHandle = request.argumentWords[1];
            result.kind = DexValueKind::Void;
            return core::Status::ok();
        }
        if (reference.classDescriptor == "Landroid/view/View;" &&
            reference.prototypeDescriptor == "(Landroid/content/Context;)V") {
            if (request.argumentWords.size() != 2 || request.argumentWords[1] == 0) {
                return invalid("View(Context) requires a non-null Context");
            }
            receiver->kind = AndroidObjectKind::View;
            receiver->contextHandle = request.argumentWords[1];
            result.kind = DexValueKind::Void;
            return core::Status::ok();
        }

        if (reference.classDescriptor == "Ljava/lang/Object;" ||
            reference.classDescriptor == "Landroid/content/ContextWrapper;" ||
            reference.classDescriptor == "Landroid/view/ContextThemeWrapper;" ||
            reference.classDescriptor == "Landroid/app/Activity;") {
            result.kind = DexValueKind::Void;
            return core::Status::ok();
        }
    }

    if (reference.classDescriptor == "Landroid/view/SurfaceView;" &&
        reference.name == "getHolder" &&
        reference.prototypeDescriptor == "()Landroid/view/SurfaceHolder;") {
        if (request.argumentWords.size() != 1 || request.argumentWords[0] == 0) {
            return invalid("SurfaceView.getHolder requires a receiver");
        }
        AndroidObjectHandle surface = 0;
        auto status = ensureSurfaceForView(request.argumentWords[0], surface);
        if (!status) return status;
        const auto* view = object(request.argumentWords[0]);
        if (view == nullptr || view->relatedHandle == 0) {
            return invalid("SurfaceView.getHolder lost its SurfaceHolder relation");
        }
        result.kind = DexValueKind::ObjectReference;
        result.bits = view->relatedHandle;
        return core::Status::ok();
    }

    if (reference.classDescriptor == "Landroid/view/SurfaceHolder;" &&
        reference.name == "getSurface" &&
        reference.prototypeDescriptor == "()Landroid/view/Surface;") {
        if (request.argumentWords.size() != 1 || request.argumentWords[0] == 0) {
            return invalid("SurfaceHolder.getSurface requires a receiver");
        }
        const auto* holder = object(request.argumentWords[0]);
        if (holder == nullptr || holder->kind != AndroidObjectKind::SurfaceHolder ||
            holder->relatedHandle == 0 || nativeWindowForSurface(holder->relatedHandle) == nullptr) {
            return invalid("SurfaceHolder.getSurface has no live Mosaic Surface");
        }
        result.kind = DexValueKind::ObjectReference;
        result.bits = holder->relatedHandle;
        return core::Status::ok();
    }

    if (reference.classDescriptor == "Landroid/widget/TextView;" &&
        reference.name == "setText" &&
        reference.prototypeDescriptor == "(Ljava/lang/CharSequence;)V") {
        if (request.argumentWords.size() != 2) {
            return invalid("TextView.setText requires receiver and CharSequence");
        }
        auto* view = mutableObject(request.argumentWords[0]);
        if (view == nullptr || view->kind != AndroidObjectKind::TextView) {
            return invalid("TextView.setText receiver is not a TextView");
        }
        if (request.argumentWords[1] == 0) {
            view->textValue.clear();
        } else {
            const auto* text = object(request.argumentWords[1]);
            if (text == nullptr || text->kind != AndroidObjectKind::String) {
                return unsupported("TextView.setText currently supports String CharSequence values");
            }
            view->textValue = text->stringValue;
        }
        result.kind = DexValueKind::Void;
        return core::Status::ok();
    }

    if (reference.classDescriptor == "Landroid/app/Activity;" &&
        reference.name == "setContentView" &&
        reference.prototypeDescriptor == "(Landroid/view/View;)V") {
        if (request.argumentWords.size() != 2 || request.argumentWords[0] == 0 ||
            request.argumentWords[1] == 0) {
            return invalid("Activity.setContentView requires Activity and View");
        }
        const auto* activity = object(request.argumentWords[0]);
        const auto* view = object(request.argumentWords[1]);
        if (activity == nullptr || activity->kind != AndroidObjectKind::Activity ||
            view == nullptr || !isViewKind(view->kind)) {
            return invalid("Activity.setContentView received incompatible object handles");
        }
        contentViewHandle_ = request.argumentWords[1];
        result.kind = DexValueKind::Void;
        return core::Status::ok();
    }

    if (reference.name == "getApplicationContext" &&
        reference.prototypeDescriptor == "()Landroid/content/Context;" &&
        !request.argumentWords.empty() && request.argumentWords[0] != 0) {
        result.kind = DexValueKind::ObjectReference;
        result.bits = request.argumentWords[0];
        return core::Status::ok();
    }

    return unsupported(std::string("Android framework method is not implemented yet: ") +
                       methodIdentity(reference));
}

core::Status AndroidExecutionContext::dispatchInvoke(const LoadedDex& callerDex,
                                                      const DexInvokeRequest& request,
                                                      uint32_t depth,
                                                      DexResult& result) {
    if (depth > config_.maximumCallDepth) {
        return unsupported("Android interpreted call depth exceeded runtime limit");
    }

    DexMethodReference reference;
    auto status = cachedMethodReference(callerDex, request.methodIndex, reference);
    if (!status) return status;

    const LoadedDex* targetDex = nullptr;
    DexMethodDefinition targetMethod;

    switch (request.kind) {
        case DexInvokeKind::Virtual:
        case DexInvokeKind::Interface: {
            if (request.argumentWords.empty()) {
                return invalid("Android virtual/interface invoke has no receiver");
            }
            std::string frameworkClass;
            status = resolveVirtualTarget(request.argumentWords[0], reference.name,
                                          reference.prototypeDescriptor,
                                          targetDex, targetMethod, frameworkClass);
            if (!status) return status;
            if (targetDex != nullptr) {
                return executeDefinedMethodInternal(*targetDex, targetMethod,
                                                    request.argumentWords, depth, result);
            }
            if (!isFrameworkDescriptor(reference.classDescriptor) && !frameworkClass.empty()) {
                reference.classDescriptor = std::move(frameworkClass);
            }
            return dispatchFramework(reference, request, result);
        }

        case DexInvokeKind::Super:
        case DexInvokeKind::Direct:
        case DexInvokeKind::Static:
            status = findAppMethod(reference.classDescriptor, reference.name,
                                   reference.prototypeDescriptor, targetDex, targetMethod);
            if (status) {
                return executeDefinedMethodInternal(*targetDex, targetMethod,
                                                    request.argumentWords, depth, result);
            }
            if (status.code != core::StatusCode::NotFound) return status;
            return dispatchFramework(reference, request, result);
    }

    return unsupported("Android invoke dispatch category is unsupported");
}

core::Status AndroidExecutionContext::executeDefinedMethodInternal(
    const LoadedDex& dex,
    const DexMethodDefinition& method,
    std::span<const DexRegister> incomingWords,
    uint32_t depth,
    DexResult& result) {
    result = {};
    if (depth > config_.maximumCallDepth) {
        return unsupported("Android interpreted call depth exceeded runtime limit");
    }
    if ((method.accessFlags & kAccAbstract) != 0) {
        return unsupported("Android attempted to execute an abstract application method");
    }
    if ((method.accessFlags & kAccNative) != 0) {
        if (method.codeOffset != 0) {
            return invalid("Android native DEX method unexpectedly has a code_item");
        }
        auto invoker = nativeMethodInvoker_.lock();
        if (!invoker) {
            return unsupported("Android application native/JNI method has no attached native invoker");
        }
        return invoker->invokeNativeMethod(method, incomingWords, result);
    }
    if (method.codeOffset == 0) {
        return invalid("Android non-native application method has no code_item");
    }

    DexCodeItemView code;
    auto status = parseDexCodeItem(dex.bytes, method.codeOffset, code);
    if (!status) return status;
    if (incomingWords.size() != code.insSize) {
        return invalid("Android interpreted call argument words do not match code_item ins_size");
    }

    DexFrame frame;
    frame.registers.resize(code.registersSize, 0);
    const size_t firstIncoming = frame.registers.size() - code.insSize;
    std::copy(incomingWords.begin(), incomingWords.end(),
              frame.registers.begin() + static_cast<std::ptrdiff_t>(firstIncoming));

    MethodDelegate delegate(*this, dex, depth);
    DexInterpreterOutcome outcome;
    status = interpretDexCode(code, frame, &delegate,
                              config_.maximumStepsPerMethod, outcome);
    if (!status) return status;
    if (outcome.exit != DexInterpreterExit::Returned) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "Android interpreted method ended without a return");
    }
    result = outcome.result;
    return core::Status::ok();
}

core::Status AndroidExecutionContext::executeDefinedMethod(
    std::string_view dexEntryName,
    const DexMethodDefinition& method,
    std::span<const DexRegister> incomingWords,
    DexResult& result) {
    const auto* dex = dexByName(dexEntryName);
    if (dex == nullptr) {
        return core::Status::error(core::StatusCode::NotFound,
                                   "Android method owner DEX is not loaded");
    }
    return executeDefinedMethodInternal(*dex, method, incomingWords, 0, result);
}

core::Status AndroidExecutionContext::executeActivityOnCreate(
    std::string_view launcherClassDescriptor,
    const DexApkMethodDefinition& method,
    AndroidObjectHandle activity,
    AndroidObjectHandle savedInstanceState) {
    auto* objectInfo = mutableObject(activity);
    if (objectInfo == nullptr || objectInfo->classDescriptor != launcherClassDescriptor) {
        return invalid("Android launcher Activity handle has the wrong runtime class");
    }
    objectInfo->kind = AndroidObjectKind::Activity;

    const DexRegister incoming[] = {activity, savedInstanceState};
    DexResult result;
    auto status = executeDefinedMethod(method.dexEntryName, method.method, incoming, result);
    if (!status) return status;
    if (result.kind != DexValueKind::Void) {
        return invalid("Android Activity.onCreate returned a non-void value");
    }
    return core::Status::ok();
}

}  // namespace mosaic::android
