#include <mosaic/objc/RuntimeBridge.h>

#include "RuntimeBridgeInternal.h"

#if defined(__APPLE__)

#include <dlfcn.h>
#include <objc/runtime.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <mosaic/core/Log.h>
#include <mosaic/core/Status.h>

namespace mosaic::objc {


using detail::CategoryDescriptor;
using detail::ClassDescriptor;
using detail::MethodDescriptor;
using detail::ProtocolDescriptor;
using detail::collectCategories;
using detail::collectClasses;
using detail::collectProtocols;
using detail::guestString;
using detail::kClassDataOffset;
using detail::kClassDataPointerMask;
using detail::kClassObjectSize;
using detail::kClassROSize;
using detail::parsePointerList;
using detail::readLittle64;
using detail::runtimeOffset;
using detail::writeLittle64;

namespace {
void addProtocolMethods(Protocol* protocol, const std::vector<MethodDescriptor>& methods,
                        BOOL required, BOOL instance, ObjectiveCImageInfo& info) {
    for (const auto& method : methods) {
        protocol_addMethodDescription(protocol, method.selector, method.types.c_str(), required,
                                      instance);
        ++info.protocolMethodsRegistered;
    }
}

core::Status rewriteProtocolPointerList(
    loader::MappedImage& image, uint64_t listAddress,
    const std::unordered_map<uint64_t, Protocol*>& replacements) {
    if (listAddress == 0) {
        return core::Status::ok();
    }
    std::vector<uint64_t> pointers;
    auto status = parsePointerList(image, listAddress, pointers,
                                   "Objective-C protocol reference list");
    if (!status) {
        return status;
    }
    size_t listOffset = 0;
    status = runtimeOffset(image, listAddress,
                           sizeof(uint64_t) + pointers.size() * sizeof(uint64_t), listOffset,
                           "Objective-C protocol reference list");
    if (!status) {
        return status;
    }
    for (size_t index = 0; index < pointers.size(); ++index) {
        if (const auto replacement = replacements.find(pointers[index]);
            replacement != replacements.end()) {
            writeLittle64(image.mutableBytesForRelocation(),
                          listOffset + sizeof(uint64_t) + index * sizeof(uint64_t),
                          reinterpret_cast<uint64_t>(replacement->second));
        }
    }
    return core::Status::ok();
}

core::Status classProtocolListAddress(const loader::MappedImage& image, uint64_t classAddress,
                                      uint64_t& out) {
    size_t classOffset = 0;
    auto status = runtimeOffset(image, classAddress, kClassObjectSize, classOffset,
                                "Objective-C class object");
    if (!status) {
        return status;
    }
    const uint64_t dataAddress =
        readLittle64(image.bytes(), classOffset + kClassDataOffset) & kClassDataPointerMask;
    size_t roOffset = 0;
    status = runtimeOffset(image, dataAddress, kClassROSize, roOffset,
                           "Objective-C class metadata");
    if (!status) {
        return status;
    }
    out = readLittle64(image.bytes(), roOffset + 40);
    return core::Status::ok();
}

core::Status rewriteProtocolReferences(
    loader::MappedImage& image, const std::vector<ClassDescriptor>& classes,
    const std::vector<CategoryDescriptor>& categories,
    const std::vector<ProtocolDescriptor>& protocols,
    const std::unordered_map<uint64_t, Protocol*>& replacements) {
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_protolist" && section.name != "__objc_protorefs") {
                continue;
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value() || section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C protocol section is invalid");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                const size_t pointerOffset = *sectionOffset + index * sizeof(uint64_t);
                const uint64_t original = readLittle64(image.bytes(), pointerOffset);
                if (const auto replacement = replacements.find(original);
                    replacement != replacements.end()) {
                    writeLittle64(image.mutableBytesForRelocation(), pointerOffset,
                                  reinterpret_cast<uint64_t>(replacement->second));
                }
            }
        }
    }
    for (const auto& descriptor : protocols) {
        auto status = rewriteProtocolPointerList(image, descriptor.adoptedProtocolList,
                                                 replacements);
        if (!status) {
            return status;
        }
    }
    for (const auto& descriptor : classes) {
        uint64_t protocolList = 0;
        auto status = classProtocolListAddress(image, descriptor.address, protocolList);
        if (!status) {
            return status;
        }
        status = rewriteProtocolPointerList(image, protocolList, replacements);
        if (!status) {
            return status;
        }
        size_t classOffset = 0;
        status = runtimeOffset(image, descriptor.address, kClassObjectSize, classOffset,
                               "Objective-C class object");
        if (!status) {
            return status;
        }
        const uint64_t metaClass = readLittle64(image.bytes(), classOffset);
        status = classProtocolListAddress(image, metaClass, protocolList);
        if (!status) {
            return status;
        }
        status = rewriteProtocolPointerList(image, protocolList, replacements);
        if (!status) {
            return status;
        }
    }
    for (const auto& descriptor : categories) {
        auto status = rewriteProtocolPointerList(image, descriptor.protocolList, replacements);
        if (!status) {
            return status;
        }
    }
    return core::Status::ok();
}

core::Status registerProtocols(loader::MappedImage& image,
                               const std::vector<ClassDescriptor>& classes,
                               const std::vector<CategoryDescriptor>& categories,
                               const std::vector<ProtocolDescriptor>& protocols,
                               ObjectiveCImageInfo& info) {
    struct Registration {
        Protocol* protocol = nullptr;
        bool registered = false;
        bool newlyAllocated = false;
    };
    std::unordered_map<uint64_t, Registration> registrations;
    std::unordered_map<uint64_t, Protocol*> replacements;
    for (const auto& descriptor : protocols) {
        Protocol* protocol = objc_getProtocol(descriptor.name.c_str());
        const bool existing = protocol != nullptr;
        if (!existing) {
            protocol = objc_allocateProtocol(descriptor.name.c_str());
        }
        if (protocol == nullptr) {
            return core::Status::error(core::StatusCode::InternalError,
                                       "Objective-C runtime could not allocate a guest protocol");
        }
        registrations.emplace(descriptor.address,
                              Registration{protocol, existing, !existing});
        replacements.emplace(descriptor.address, protocol);
    }

    size_t remaining = static_cast<size_t>(std::count_if(
        registrations.begin(), registrations.end(),
        [](const auto& entry) { return entry.second.newlyAllocated; }));
    while (remaining > 0) {
        bool madeProgress = false;
        for (const auto& descriptor : protocols) {
            auto& registration = registrations.at(descriptor.address);
            if (registration.registered) {
                continue;
            }
            bool dependenciesReady = true;
            for (const uint64_t adopted : descriptor.adoptedProtocols) {
                if (const auto dependency = registrations.find(adopted);
                    dependency != registrations.end() && !dependency->second.registered) {
                    dependenciesReady = false;
                    break;
                }
            }
            if (!dependenciesReady) {
                continue;
            }
            for (const uint64_t adopted : descriptor.adoptedProtocols) {
                Protocol* adoptedProtocol = reinterpret_cast<Protocol*>(adopted);
                if (const auto dependency = registrations.find(adopted);
                    dependency != registrations.end()) {
                    adoptedProtocol = dependency->second.protocol;
                }
                if (adoptedProtocol == nullptr) {
                    return core::Status::error(core::StatusCode::InvalidFormat,
                                               "Objective-C adopted protocol is unavailable");
                }
                protocol_addProtocol(registration.protocol, adoptedProtocol);
            }
            addProtocolMethods(registration.protocol, descriptor.requiredInstanceMethods, YES,
                               YES, info);
            addProtocolMethods(registration.protocol, descriptor.requiredClassMethods, YES, NO,
                               info);
            addProtocolMethods(registration.protocol, descriptor.optionalInstanceMethods, NO,
                               YES, info);
            addProtocolMethods(registration.protocol, descriptor.optionalClassMethods, NO, NO,
                               info);
            objc_registerProtocol(registration.protocol);
            registration.registered = true;
            ++info.protocolsRegistered;
            --remaining;
            madeProgress = true;
        }
        if (!madeProgress) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Objective-C protocol dependency graph cannot be resolved");
        }
    }
    return rewriteProtocolReferences(image, classes, categories, protocols, replacements);
}

void installMethods(Class destination, const std::vector<MethodDescriptor>& methods,
                    ObjectiveCImageInfo& info) {
    for (const auto& method : methods) {
        class_replaceMethod(destination, method.selector,
                            reinterpret_cast<IMP>(method.implementation),
                            method.types.c_str());
        ++info.methodsRegistered;
    }
}

core::Status registerCategories(const loader::MappedImage& image,
                                const std::vector<CategoryDescriptor>& categories,
                                ObjectiveCImageInfo& info) {
    for (const auto& category : categories) {
        Class targetClass = reinterpret_cast<Class>(category.targetClass);
        Class metaClass = object_getClass(reinterpret_cast<id>(targetClass));
        if (metaClass == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "Objective-C category target class is unavailable");
        }
        installMethods(targetClass, category.instanceMethods, info);
        installMethods(metaClass, category.classMethods, info);
        std::vector<uint64_t> protocols;
        auto status = parsePointerList(image, category.protocolList, protocols,
                                       "Objective-C category protocol list");
        if (!status) {
            return status;
        }
        for (const uint64_t protocol : protocols) {
            auto* runtimeProtocol = reinterpret_cast<Protocol*>(protocol);
            if (runtimeProtocol == nullptr ||
                (!class_conformsToProtocol(targetClass, runtimeProtocol) &&
                 !class_addProtocol(targetClass, runtimeProtocol))) {
                return core::Status::error(core::StatusCode::InternalError,
                                           "Objective-C category protocol could not be installed");
            }
        }
        ++info.categoriesRegistered;
    }
    return core::Status::ok();
}

core::Status invokeLoadMethods(const std::vector<ClassDescriptor>& classes,
                               const std::vector<CategoryDescriptor>& categories,
                               ObjectiveCImageInfo& info) {
    using LoadMethod = void (*)(id, SEL);
    const SEL loadSelector = sel_registerName("load");
    std::unordered_map<uint64_t, bool> invokedClasses;
    for (const auto& descriptor : classes) {
        invokedClasses.emplace(descriptor.address, false);
    }
    size_t remaining = classes.size();
    while (remaining > 0) {
        bool madeProgress = false;
        for (const auto& descriptor : classes) {
            if (invokedClasses.at(descriptor.address)) {
                continue;
            }
            if (const auto superclass = invokedClasses.find(descriptor.superclass);
                superclass != invokedClasses.end() && !superclass->second) {
                continue;
            }
            if (descriptor.loadImplementation != 0) {
                core::logMessage(core::LogLevel::Info, "objc",
                                 "invoking guest +load: " + descriptor.name);
                reinterpret_cast<LoadMethod>(descriptor.loadImplementation)(
                    reinterpret_cast<id>(descriptor.address), loadSelector);
                core::logMessage(core::LogLevel::Info, "objc",
                                 "completed guest +load: " + descriptor.name);
                ++info.loadMethodsInvoked;
            }
            invokedClasses.at(descriptor.address) = true;
            --remaining;
            madeProgress = true;
        }
        if (!madeProgress) {
            return core::Status::error(
                core::StatusCode::Unsupported,
                "Objective-C +load superclass graph cannot be resolved");
        }
    }
    for (const auto& category : categories) {
        const auto loadMethod = std::find_if(
            category.classMethods.begin(), category.classMethods.end(),
            [](const auto& method) {
                return std::string_view(sel_getName(method.selector)) == "load";
            });
        if (loadMethod == category.classMethods.end()) {
            continue;
        }
        core::logMessage(core::LogLevel::Info, "objc",
                         "invoking guest category +load: " + category.name);
        reinterpret_cast<LoadMethod>(loadMethod->implementation)(
            reinterpret_cast<id>(category.targetClass), loadSelector);
        core::logMessage(core::LogLevel::Info, "objc",
                         "completed guest category +load: " + category.name);
        ++info.loadMethodsInvoked;
    }
    return core::Status::ok();
}

core::Status imageInfoAddress(const loader::MappedImage& image, uint64_t& out) {
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_imageinfo") {
                continue;
            }
            if (section.size < 8) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C image info is truncated");
            }
            const auto address = image.runtimeAddressForVMAddress(section.virtualAddress);
            if (address.has_value()) {
                out = *address;
                return core::Status::ok();
            }
        }
    }
    return core::Status::error(core::StatusCode::InvalidFormat,
                               "Objective-C classes require __objc_imageinfo");
}

}  // namespace

uint64_t internSelector(std::string_view name) {
    return reinterpret_cast<uint64_t>(detail::registerSelectorName(name));
}

std::string_view selectorName(uint64_t selector) {
    return detail::selectorName(reinterpret_cast<SEL>(selector));
}

std::optional<uint64_t> classAddress(std::string_view className) {
    const std::string name(className);
    if (Class cls = objc_getClass(name.c_str()); cls != Nil) {
        return reinterpret_cast<uint64_t>(cls);
    }
    return std::nullopt;
}

std::optional<uint64_t> superclassAddress(uint64_t classValue) {
    if (classValue == 0) return std::nullopt;
    Class superclass = class_getSuperclass(reinterpret_cast<Class>(classValue));
    return superclass == Nil
        ? std::optional<uint64_t>(0)
        : std::optional<uint64_t>(reinterpret_cast<uint64_t>(superclass));
}

std::optional<ObjectiveCMethodResolution> resolveMethod(
    uint64_t classValue, uint64_t selector, bool classMethod) {
    if (classValue == 0 || selector == 0) return std::nullopt;
    Class cls = reinterpret_cast<Class>(classValue);
    SEL sel = reinterpret_cast<SEL>(selector);
    Method method = classMethod ? class_getClassMethod(cls, sel)
                                : class_getInstanceMethod(cls, sel);
    if (method == nullptr) return std::nullopt;
    ObjectiveCMethodResolution result;
    result.implementation = reinterpret_cast<uint64_t>(method_getImplementation(method));
    result.ownerClass = classValue;
    const char* typeEncoding = method_getTypeEncoding(method);
    result.typeEncoding = typeEncoding != nullptr ? typeEncoding : "";
    result.classMethod = classMethod;
    return result;
}

void initializeRuntimeBridge() {
    core::logMessage(core::LogLevel::Info, "objc", "native runtime bridge initialized");
}

bool hasNativeClass(std::string_view className) {
    return nativeClass(className) != nullptr;
}

void* nativeClass(std::string_view className) {
    const std::string name(className);
    return static_cast<void*>(objc_getClass(name.c_str()));
}

void* nativeMetaClass(std::string_view className) {
    const std::string name(className);
    Class cls = objc_getClass(name.c_str());
    return cls == nullptr ? nullptr
                          : static_cast<void*>(object_getClass(reinterpret_cast<id>(cls)));
}

core::Status prepareImage(loader::MappedImage& image, ObjectiveCImageInfo& out) {
    ObjectiveCImageInfo prepared;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_selrefs") {
                continue;
            }
            if (section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C selector section has a partial pointer");
            }
            const auto sectionOffset =
                image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C selector section is outside guest memory");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                const size_t pointerOffset = *sectionOffset + index * sizeof(uint64_t);
                const uint64_t stringAddress = readLittle64(image.bytes(), pointerOffset);
                if (stringAddress == 0) {
                    continue;
                }
                std::string selectorName;
                auto status = guestString(image, stringAddress, selectorName,
                                          "Objective-C selector name");
                if (!status) {
                    return status;
                }
                const SEL selector = sel_registerName(selectorName.c_str());
                writeLittle64(image.mutableBytesForRelocation(), pointerOffset,
                              reinterpret_cast<uint64_t>(selector));
                ++prepared.selectorsRegistered;
            }
        }
    }
    std::vector<ClassDescriptor> classes;
    auto status = collectClasses(image, classes);
    if (!status) {
        return status;
    }
    std::vector<CategoryDescriptor> categories;
    status = collectCategories(image, categories);
    if (!status) {
        return status;
    }
    std::vector<ProtocolDescriptor> protocols;
    status = collectProtocols(image, protocols);
    if (!status) {
        return status;
    }
    status = registerProtocols(image, classes, categories, protocols, prepared);
    if (!status) {
        return status;
    }
    out = prepared;
    return core::Status::ok();
}

core::Status registerImage(const loader::MappedImage& image, ObjectiveCImageInfo& info) {
    std::vector<ClassDescriptor> classes;
    auto status = collectClasses(image, classes);
    if (!status) {
        return status;
    }
    std::vector<CategoryDescriptor> categories;
    status = collectCategories(image, categories);
    if (!status) {
        return status;
    }
    if (!classes.empty()) {
        uint64_t objcImageInfo = 0;
        status = imageInfoAddress(image, objcImageInfo);
        if (!status) {
            return status;
        }
        using ReadClassPair = Class (*)(Class, const void*);
        auto* symbol = dlsym(RTLD_DEFAULT, "objc_readClassPair");
        if (symbol == nullptr) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "host Objective-C runtime lacks objc_readClassPair");
        }
        const auto readClassPair = reinterpret_cast<ReadClassPair>(symbol);
        std::unordered_map<uint64_t, bool> guestClasses;
        for (const auto& descriptor : classes) {
            guestClasses.emplace(descriptor.address, false);
        }

        size_t remaining = classes.size();
        while (remaining > 0) {
            bool madeProgress = false;
            for (const auto& descriptor : classes) {
                if (guestClasses.at(descriptor.address)) {
                    continue;
                }
                if (const auto superclass = guestClasses.find(descriptor.superclass);
                    superclass != guestClasses.end() && !superclass->second) {
                    continue;
                }
                if (objc_getClass(descriptor.name.c_str()) != nullptr) {
                    return core::Status::error(
                        core::StatusCode::Unsupported,
                        "Objective-C guest class conflicts with a host class");
                }
                Class guestClass = reinterpret_cast<Class>(descriptor.address);
                if (readClassPair(guestClass, reinterpret_cast<const void*>(objcImageInfo)) !=
                    guestClass) {
                    return core::Status::error(
                        core::StatusCode::InternalError,
                        "Objective-C runtime rejected a guest class pair");
                }
                guestClasses.at(descriptor.address) = true;
                ++info.classesRegistered;
                info.methodsRegistered += descriptor.methodCount;
                info.ivarsRegistered += descriptor.ivarCount;
                --remaining;
                madeProgress = true;
            }
            if (!madeProgress) {
                return core::Status::error(
                    core::StatusCode::Unsupported,
                    "Objective-C guest superclass graph cannot be resolved");
            }
        }
    }
    status = registerCategories(image, categories, info);
    if (!status) {
        return status;
    }
    return invokeLoadMethods(classes, categories, info);
}

}  // namespace mosaic::objc

#elif !defined(_WIN32) || !defined(MOSAIC_USE_LIBOBJC2)

#include <mutex>
#include <unordered_map>
#include <utility>

namespace mosaic::objc {
namespace {

struct PortableMethod {
    uint64_t implementation = 0;
    std::string types;
};

struct PortableClass {
    uint64_t address = 0;
    uint64_t superclass = 0;
    std::string name;
    std::unordered_map<uint64_t, PortableMethod> instanceMethods;
    std::unordered_map<uint64_t, PortableMethod> classMethods;
};

struct PortableRegistry {
    std::mutex mutex;
    std::unordered_map<uint64_t, PortableClass> classes;
    std::unordered_map<std::string, uint64_t> classesByName;
    std::vector<detail::CategoryDescriptor> pendingCategories;
};

PortableRegistry& portableRegistry() {
    static auto* registry = new PortableRegistry;
    return *registry;
}

void installMethods(std::unordered_map<uint64_t, PortableMethod>& target,
                    const std::vector<detail::MethodDescriptor>& methods) {
    for (const auto& method : methods) {
        if (method.selector == nullptr || method.implementation == 0) continue;
        target.insert_or_assign(
            reinterpret_cast<uint64_t>(method.selector),
            PortableMethod{method.implementation, method.types});
    }
}

bool installCategory(PortableRegistry& registry,
                     const detail::CategoryDescriptor& category,
                     ObjectiveCImageInfo* info) {
    auto target = registry.classes.find(category.targetClass);
    if (target == registry.classes.end()) return false;
    installMethods(target->second.instanceMethods, category.instanceMethods);
    installMethods(target->second.classMethods, category.classMethods);
    if (info != nullptr) {
        ++info->categoriesRegistered;
        info->methodsRegistered += category.instanceMethods.size() + category.classMethods.size();
    }
    return true;
}

void applyPendingCategories(PortableRegistry& registry, ObjectiveCImageInfo* info) {
    auto it = registry.pendingCategories.begin();
    while (it != registry.pendingCategories.end()) {
        if (installCategory(registry, *it, info)) {
            it = registry.pendingCategories.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace

uint64_t internSelector(std::string_view name) {
    return reinterpret_cast<uint64_t>(detail::registerSelectorName(name));
}

std::string_view selectorName(uint64_t selector) {
    return detail::selectorName(reinterpret_cast<SEL>(selector));
}

std::optional<uint64_t> classAddress(std::string_view className) {
    auto& registry = portableRegistry();
    std::lock_guard lock(registry.mutex);
    const auto found = registry.classesByName.find(std::string(className));
    return found == registry.classesByName.end()
        ? std::nullopt : std::optional<uint64_t>(found->second);
}

std::optional<uint64_t> superclassAddress(uint64_t classValue) {
    if (classValue == 0) return std::nullopt;
    auto& registry = portableRegistry();
    std::lock_guard lock(registry.mutex);
    const auto cls = registry.classes.find(classValue);
    return cls == registry.classes.end()
        ? std::nullopt : std::optional<uint64_t>(cls->second.superclass);
}

std::optional<ObjectiveCMethodResolution> resolveMethod(
    uint64_t classValue, uint64_t selector, bool classMethod) {
    if (classValue == 0 || selector == 0) return std::nullopt;
    auto& registry = portableRegistry();
    std::lock_guard lock(registry.mutex);
    uint64_t current = classValue;
    for (size_t depth = 0; current != 0 && depth < 1024; ++depth) {
        const auto cls = registry.classes.find(current);
        if (cls == registry.classes.end()) return std::nullopt;
        const auto& methods = classMethod ? cls->second.classMethods : cls->second.instanceMethods;
        if (const auto method = methods.find(selector); method != methods.end()) {
            ObjectiveCMethodResolution result;
            result.implementation = method->second.implementation;
            result.ownerClass = current;
            result.typeEncoding = method->second.types;
            result.classMethod = classMethod;
            return result;
        }
        current = cls->second.superclass;
    }
    return std::nullopt;
}

void initializeRuntimeBridge() {}

bool hasNativeClass(std::string_view) {
    return false;
}

void* nativeClass(std::string_view) {
    return nullptr;
}

void* nativeMetaClass(std::string_view) {
    return nullptr;
}

core::Status prepareImage(loader::MappedImage& image, ObjectiveCImageInfo& out) {
    ObjectiveCImageInfo prepared;
    for (const auto& segment : image.info().segments) {
        for (const auto& section : segment.sections) {
            if (section.name != "__objc_selrefs") continue;
            if (section.size % sizeof(uint64_t) != 0) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C selector section has a partial pointer");
            }
            const auto sectionOffset = image.offsetForVMAddress(section.virtualAddress, section.size);
            if (!sectionOffset.has_value()) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Objective-C selector section is outside guest memory");
            }
            for (uint64_t index = 0; index < section.size / sizeof(uint64_t); ++index) {
                const size_t pointerOffset = *sectionOffset + index * sizeof(uint64_t);
                const uint64_t stringAddress = detail::readLittle64(image.bytes(), pointerOffset);
                if (stringAddress == 0) continue;
                std::string name;
                auto status = detail::guestString(image, stringAddress, name,
                                                  "Objective-C selector name");
                if (!status) return status;
                const uint64_t selector = internSelector(name);
                detail::writeLittle64(image.mutableBytesForRelocation(), pointerOffset, selector);
                ++prepared.selectorsRegistered;
            }
        }
    }
    out = prepared;
    return core::Status::ok();
}

core::Status registerImage(const loader::MappedImage& image, ObjectiveCImageInfo& info) {
    std::vector<detail::ClassDescriptor> classes;
    auto status = detail::collectClasses(image, classes);
    if (!status) return status;
    std::vector<detail::CategoryDescriptor> categories;
    status = detail::collectCategories(image, categories);
    if (!status) return status;

    auto& registry = portableRegistry();
    std::lock_guard lock(registry.mutex);
    for (const auto& descriptor : classes) {
        if (descriptor.address == 0 || descriptor.name.empty()) continue;
        if (const auto byName = registry.classesByName.find(descriptor.name);
            byName != registry.classesByName.end() && byName->second != descriptor.address) {
            return core::Status::error(core::StatusCode::Unsupported,
                                       "Objective-C guest class name conflicts with an existing portable class");
        }
        PortableClass cls;
        cls.address = descriptor.address;
        cls.superclass = descriptor.superclass;
        cls.name = descriptor.name;
        installMethods(cls.instanceMethods, descriptor.instanceMethods);
        installMethods(cls.classMethods, descriptor.classMethods);
        registry.classes.insert_or_assign(cls.address, std::move(cls));
        registry.classesByName.insert_or_assign(descriptor.name, descriptor.address);
        ++info.classesRegistered;
        info.methodsRegistered += descriptor.methodCount;
        info.ivarsRegistered += descriptor.ivarCount;
    }
    for (const auto& category : categories) {
        if (!installCategory(registry, category, &info)) {
            registry.pendingCategories.push_back(category);
        }
    }
    applyPendingCategories(registry, &info);
    return core::Status::ok();
}

}  // namespace mosaic::objc

#endif
