#include <mosaic/objc/RuntimeBridge.h>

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

#include "RuntimeBridgeInternal.h"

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
                reinterpret_cast<LoadMethod>(descriptor.loadImplementation)(
                    reinterpret_cast<id>(descriptor.address), loadSelector);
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
        reinterpret_cast<LoadMethod>(loadMethod->implementation)(
            reinterpret_cast<id>(category.targetClass), loadSelector);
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
