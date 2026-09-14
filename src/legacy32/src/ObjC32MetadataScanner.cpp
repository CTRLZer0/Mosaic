/*
 * Mosaic — Objective-C 2 ARM32 metadata scanner.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded discovery of guest Objective-C implementation pointers from
 * materialized 32-bit Mach-O metadata. No host Objective-C runtime is touched.
 */
#include <ObjC32MetadataScanner.h>

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace mosaic::legacy32 {
namespace {

constexpr size_t kPointerSize = sizeof(uint32_t);
constexpr size_t kClassObjectSize = 5U * kPointerSize;
constexpr size_t kClassIsaOffset = 0U;
constexpr size_t kClassDataBitsOffset = 4U * kPointerSize;
constexpr uint32_t kClassDataPointerMask = ~uint32_t{0x3U};

constexpr size_t kClassRONameOffset = 4U * kPointerSize;
constexpr size_t kClassROBaseMethodsOffset = 5U * kPointerSize;
constexpr size_t kCategoryMinimumSize = 4U * kPointerSize;
constexpr size_t kCategoryClassOffset = 1U * kPointerSize;
constexpr size_t kCategoryInstanceMethodsOffset = 2U * kPointerSize;
constexpr size_t kCategoryClassMethodsOffset = 3U * kPointerSize;

constexpr size_t kMethodListHeaderSize = 2U * sizeof(uint32_t);
constexpr size_t kMethodNameAbsoluteOffset = 0U;
constexpr size_t kMethodTypesAbsoluteOffset = sizeof(uint32_t);
constexpr size_t kMethodIMPAbsoluteOffset = 2U * sizeof(uint32_t);
constexpr uint32_t kMethodListRelativeFlag = 0x80000000U;
constexpr uint32_t kMethodListEntrySizeMask = 0x0000FFFFU;
constexpr uint32_t kMethodListLowFlagsMask = 0x3U;
constexpr uint32_t kMinimumAbsoluteMethodEntrySize = 3U * sizeof(uint32_t);
constexpr uint32_t kMaximumMethodEntrySize = 256U;

constexpr size_t kMaximumListEntries = 262'144U;
constexpr size_t kMaximumClassObjects = 524'288U;
constexpr size_t kMaximumMethodLists = 524'288U;
constexpr size_t kMaximumMethods = 1'000'000U;
constexpr size_t kMaximumObjCStringLength = 16U * 1024U;

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

core::Status unsupported(const char* message) {
    return core::Status::error(core::StatusCode::Unsupported, message);
}

bool addSlide32(uint32_t value, int64_t slide, uint32_t& out) {
    if (slide >= 0) {
        const uint64_t positive = static_cast<uint64_t>(slide);
        if (positive > static_cast<uint64_t>(std::numeric_limits<uint32_t>::max() - value)) {
            return false;
        }
        out = value + static_cast<uint32_t>(positive);
        return true;
    }
    const uint64_t magnitude = static_cast<uint64_t>(-(slide + 1)) + 1U;
    if (magnitude > value) return false;
    out = value - static_cast<uint32_t>(magnitude);
    return true;
}

uint32_t decodeLE32(const std::array<uint8_t, sizeof(uint32_t)>& bytes) {
    return static_cast<uint32_t>(bytes[0]) |
           (static_cast<uint32_t>(bytes[1]) << 8U) |
           (static_cast<uint32_t>(bytes[2]) << 16U) |
           (static_cast<uint32_t>(bytes[3]) << 24U);
}

core::Status read32(const GuestAddressSpace& memory, uint32_t address, uint32_t& value) {
    std::array<uint8_t, sizeof(uint32_t)> bytes{};
    auto status = memory.read(address, std::span<uint8_t>(bytes));
    if (!status) return status;
    value = decodeLE32(bytes);
    return core::Status::ok();
}

core::Status checkedAddress(uint32_t base, uint64_t offset, uint32_t& address) {
    if (offset > std::numeric_limits<uint32_t>::max() ||
        base > std::numeric_limits<uint32_t>::max() - offset) {
        return invalid("Objective-C ARM32 metadata address overflows guest range");
    }
    address = base + static_cast<uint32_t>(offset);
    return core::Status::ok();
}

bool isClassListSection(const loader::SectionInfo& section) {
    return section.name == "__objc_classlist" || section.name == "__objc_nlclslist";
}

bool isCategoryListSection(const loader::SectionInfo& section) {
    return section.name == "__objc_catlist" || section.name == "__objc_nlcatlist";
}

class Scanner {
public:
    Scanner(const GuestAddressSpace& memory,
            const loader::ImageInfo& image,
            int64_t slide,
            std::vector<uint32_t>& imps,
            ObjC32MetadataReport& report,
            std::vector<ObjC32MethodMetadata>* methods = nullptr,
            ObjC32MetadataScanner::ImportedClassNameResolver importedClassName = {})
        : memory_(memory), image_(image), slide_(slide), imps_(imps),
          report_(report), methods_(methods),
          importedClassName_(std::move(importedClassName)) {}

    core::Status run() {
        if (!loader::is32BitArchitecture(image_.architecture)) {
            return unsupported("Objective-C metadata scanner requires an ARM32 image");
        }

        for (const auto& segment : image_.segments) {
            for (const auto& section : segment.sections) {
                if (isClassListSection(section)) {
                    auto status = scanClassList(section);
                    if (!status) return status;
                } else if (isCategoryListSection(section)) {
                    auto status = scanCategoryList(section);
                    if (!status) return status;
                }
            }
        }
        return core::Status::ok();
    }

private:
    core::Status runtimeSectionBase(const loader::SectionInfo& section,
                                    uint32_t& runtimeBase) const {
        if (section.virtualAddress > std::numeric_limits<uint32_t>::max()) {
            return invalid("Objective-C ARM32 section address exceeds guest range");
        }
        if (!addSlide32(static_cast<uint32_t>(section.virtualAddress), slide_, runtimeBase)) {
            return invalid("Objective-C ARM32 slid section address exceeds guest range");
        }
        return core::Status::ok();
    }

    core::Status validatePointerListSection(const loader::SectionInfo& section,
                                            size_t& count) const {
        if ((section.size % kPointerSize) != 0U) {
            return invalid("Objective-C ARM32 pointer-list section is not 4-byte aligned");
        }
        const uint64_t count64 = section.size / kPointerSize;
        if (count64 > kMaximumListEntries || count64 > std::numeric_limits<size_t>::max()) {
            return invalid("Objective-C ARM32 pointer-list section exceeds safety limit");
        }

        uint32_t runtimeBase = 0U;
        auto status = runtimeSectionBase(section, runtimeBase);
        if (!status) return status;
        if (section.size > std::numeric_limits<size_t>::max()) {
            return invalid("Objective-C ARM32 pointer-list byte size exceeds host size_t");
        }
        status = memory_.validate(runtimeBase, static_cast<size_t>(section.size),
                                  MemoryAccess::Read);
        if (!status) return status;
        count = static_cast<size_t>(count64);
        return core::Status::ok();
    }

    core::Status readListPointer(const loader::SectionInfo& section,
                                 size_t index,
                                 uint32_t& pointer) const {
        uint32_t runtimeBase = 0U;
        auto status = runtimeSectionBase(section, runtimeBase);
        if (!status) return status;
        uint32_t address = 0U;
        status = checkedAddress(runtimeBase,
                                static_cast<uint64_t>(index) * kPointerSize,
                                address);
        if (!status) return status;
        return read32(memory_, address, pointer);
    }

    core::Status scanClassList(const loader::SectionInfo& section) {
        size_t count = 0;
        auto status = validatePointerListSection(section, count);
        if (!status) return status;
        if (count > std::numeric_limits<size_t>::max() - report_.classListEntries) {
            return invalid("Objective-C ARM32 class-list report count overflows");
        }
        report_.classListEntries += count;

        for (size_t index = 0; index < count; ++index) {
            uint32_t classPointer = 0;
            status = readListPointer(section, index, classPointer);
            if (!status) return status;
            if (classPointer == 0) {
                return invalid("Objective-C ARM32 class list contains a null class pointer");
            }
            status = scanClassObject(classPointer, true, classPointer);
            if (!status) return status;
        }
        return core::Status::ok();
    }

    core::Status scanCategoryList(const loader::SectionInfo& section) {
        size_t count = 0;
        auto status = validatePointerListSection(section, count);
        if (!status) return status;
        if (count > std::numeric_limits<size_t>::max() - report_.categoryListEntries) {
            return invalid("Objective-C ARM32 category-list report count overflows");
        }
        report_.categoryListEntries += count;

        for (size_t index = 0; index < count; ++index) {
            uint32_t categoryPointer = 0;
            status = readListPointer(section, index, categoryPointer);
            if (!status) return status;
            if (categoryPointer == 0) {
                return invalid("Objective-C ARM32 category list contains a null category pointer");
            }
            status = scanCategory(categoryPointer);
            if (!status) return status;
        }
        return core::Status::ok();
    }

    core::Status classNameForObject(uint32_t classPointer, std::string& className) const {
        auto status = memory_.validate(classPointer, kClassObjectSize, MemoryAccess::Read);
        if (!status) return status;
        uint32_t dataBits = 0;
        if (!(status = read32(memory_, classPointer + kClassDataBitsOffset, dataBits))) return status;
        const uint32_t classRO = dataBits & kClassDataPointerMask;
        if (classRO == 0) return invalid("Objective-C ARM32 class has no class_ro_t pointer");
        uint32_t nameField = 0;
        if (!(status = checkedAddress(classRO, kClassRONameOffset, nameField))) return status;
        uint32_t namePointer = 0;
        if (!(status = read32(memory_, nameField, namePointer))) return status;
        if (namePointer == 0) return invalid("Objective-C ARM32 class has no name pointer");
        status = memory_.readCString(namePointer, kMaximumObjCStringLength, className);
        if (!status) return status;
        if (className.empty()) return invalid("Objective-C ARM32 class name is empty");
        return core::Status::ok();
    }

    core::Status scanClassObject(uint32_t classPointer, bool scanMetaClass,
                                 uint32_t dispatchClassPointer) {
        if (!visitedClasses_.insert(classPointer).second) return core::Status::ok();
        if (visitedClasses_.size() > kMaximumClassObjects) {
            return invalid("Objective-C ARM32 class graph exceeds safety limit");
        }
        ++report_.classObjectsVisited;

        auto status = memory_.validate(classPointer, kClassObjectSize, MemoryAccess::Read);
        if (!status) return status;

        uint32_t isa = 0;
        uint32_t dataBits = 0;
        if (!(status = read32(memory_, classPointer + kClassIsaOffset, isa))) return status;
        if (!(status = read32(memory_, classPointer + kClassDataBitsOffset, dataBits))) return status;

        const uint32_t classRO = dataBits & kClassDataPointerMask;
        if (classRO == 0) {
            return invalid("Objective-C ARM32 class has no class_ro_t pointer");
        }

        std::string className;
        if (methods_ != nullptr) {
            status = classNameForObject(classPointer, className);
            if (!status) return status;
        }

        uint32_t methodsAddress = 0;
        uint32_t fieldAddress = 0;
        if (!(status = checkedAddress(classRO, kClassROBaseMethodsOffset, fieldAddress))) {
            return status;
        }
        if (!(status = read32(memory_, fieldAddress, methodsAddress))) return status;
        if (methodsAddress != 0) {
            status = scanMethodList(methodsAddress, className,
                                    dispatchClassPointer, !scanMetaClass);
            if (!status) return status;
        }

        if (scanMetaClass && isa != 0 && isa != classPointer) {
            status = scanClassObject(isa, false, dispatchClassPointer);
            if (!status) return status;
        }
        return core::Status::ok();
    }

    core::Status scanCategory(uint32_t categoryPointer) {
        auto status = memory_.validate(categoryPointer, kCategoryMinimumSize, MemoryAccess::Read);
        if (!status) return status;

        uint32_t classPointer = 0;
        uint32_t instanceMethods = 0;
        uint32_t classMethods = 0;
        if (!(status = read32(memory_, categoryPointer + kCategoryClassOffset,
                              classPointer))) return status;
        if (!(status = read32(memory_, categoryPointer + kCategoryInstanceMethodsOffset,
                              instanceMethods))) return status;
        if (!(status = read32(memory_, categoryPointer + kCategoryClassMethodsOffset,
                              classMethods))) return status;

        if (classPointer == 0) {
            return invalid("Objective-C ARM32 category has no target class pointer");
        }
        std::string className;
        if (methods_ != nullptr) {
            status = classNameForObject(classPointer, className);
            if (!status) {
                // Categories are allowed to target a dyld-bound platform class
                // token. Let the image-set owner prove that token's canonical
                // Objective-C class name so the ABI catalog keeps the guest IMP.
                className.clear();
                if (importedClassName_) {
                    if (auto imported = importedClassName_(classPointer); imported.has_value())
                        className = std::move(*imported);
                }
            }
        }
        if (instanceMethods != 0) {
            status = scanMethodList(instanceMethods, className, classPointer, false);
            if (!status) return status;
        }
        if (classMethods != 0) {
            status = scanMethodList(classMethods, className, classPointer, true);
            if (!status) return status;
        }
        return core::Status::ok();
    }

    core::Status scanMethodList(uint32_t listPointer,
                                std::string_view className,
                                uint32_t dispatchClassPointer,
                                bool classMethod) {
        if (!visitedMethodLists_.insert(listPointer).second) return core::Status::ok();
        if (visitedMethodLists_.size() > kMaximumMethodLists) {
            return invalid("Objective-C ARM32 method-list graph exceeds safety limit");
        }
        ++report_.methodListsVisited;

        auto status = memory_.validate(listPointer, kMethodListHeaderSize, MemoryAccess::Read);
        if (!status) return status;

        uint32_t entsizeAndFlags = 0;
        uint32_t count = 0;
        if (!(status = read32(memory_, listPointer, entsizeAndFlags))) return status;
        if (!(status = read32(memory_, listPointer + sizeof(uint32_t), count))) return status;

        if ((entsizeAndFlags & kMethodListRelativeFlag) != 0) {
            return unsupported("Objective-C ARM32 relative method lists are not supported by Legacy32 AOT preparation");
        }

        const uint32_t entrySize =
            (entsizeAndFlags & kMethodListEntrySizeMask) & ~kMethodListLowFlagsMask;
        if (entrySize < kMinimumAbsoluteMethodEntrySize ||
            entrySize > kMaximumMethodEntrySize ||
            (entrySize % sizeof(uint32_t)) != 0U) {
            return invalid("Objective-C ARM32 method-list entry size is invalid");
        }
        if (count > kMaximumMethods - report_.methodsVisited) {
            return invalid("Objective-C ARM32 method count exceeds safety limit");
        }

        const uint64_t entriesBytes = static_cast<uint64_t>(count) * entrySize;
        const uint64_t totalBytes = kMethodListHeaderSize + entriesBytes;
        if (totalBytes > std::numeric_limits<size_t>::max()) {
            return invalid("Objective-C ARM32 method-list byte size overflows host size_t");
        }
        status = memory_.validate(listPointer, static_cast<size_t>(totalBytes),
                                  MemoryAccess::Read);
        if (!status) return status;

        for (uint32_t index = 0; index < count; ++index) {
            const uint64_t entryOffset = kMethodListHeaderSize +
                                         static_cast<uint64_t>(index) * entrySize;
            uint32_t impAddress = 0;
            uint32_t fieldAddress = 0;
            status = checkedAddress(listPointer,
                                    entryOffset + kMethodIMPAbsoluteOffset,
                                    fieldAddress);
            if (!status) return status;
            if (!(status = read32(memory_, fieldAddress, impAddress))) return status;
            if (impAddress == 0) {
                return invalid("Objective-C ARM32 method metadata contains a null IMP");
            }
            imps_.push_back(impAddress);

            if (methods_ != nullptr && !className.empty()) {
                uint32_t nameAddress = 0;
                uint32_t typesAddress = 0;
                if (!(status = checkedAddress(listPointer,
                        entryOffset + kMethodNameAbsoluteOffset, fieldAddress))) return status;
                if (!(status = read32(memory_, fieldAddress, nameAddress))) return status;
                if (!(status = checkedAddress(listPointer,
                        entryOffset + kMethodTypesAbsoluteOffset, fieldAddress))) return status;
                if (!(status = read32(memory_, fieldAddress, typesAddress))) return status;
                if (nameAddress == 0 || typesAddress == 0) {
                    return invalid("Objective-C ARM32 method has null name/type metadata");
                }
                ObjC32MethodMetadata method;
                method.className.assign(className);
                method.classMethod = classMethod;
                method.classAddress = dispatchClassPointer;
                method.selectorAddress = nameAddress;
                method.imp = impAddress;
                if (!(status = memory_.readCString(nameAddress, kMaximumObjCStringLength,
                                                    method.selector))) return status;
                if (!(status = memory_.readCString(typesAddress, kMaximumObjCStringLength,
                                                    method.typeEncoding))) return status;
                if (method.selector.empty() || method.typeEncoding.empty()) {
                    return invalid("Objective-C ARM32 method has empty name/type metadata");
                }
                methods_->push_back(std::move(method));
            }
            ++report_.methodsVisited;
        }
        return core::Status::ok();
    }

    const GuestAddressSpace& memory_;
    const loader::ImageInfo& image_;
    int64_t slide_ = 0;
    std::vector<uint32_t>& imps_;
    ObjC32MetadataReport& report_;
    std::vector<ObjC32MethodMetadata>* methods_ = nullptr;
    ObjC32MetadataScanner::ImportedClassNameResolver importedClassName_;
    std::unordered_set<uint32_t> visitedClasses_;
    std::unordered_set<uint32_t> visitedMethodLists_;
};

}  // namespace

core::Status ObjC32MetadataScanner::collectIMPs(
    const GuestAddressSpace& memory,
    const loader::ImageInfo& image,
    int64_t slide,
    std::vector<uint32_t>& encodedIMPs,
    ObjC32MetadataReport* report) {
    encodedIMPs.clear();
    ObjC32MetadataReport localReport;
    Scanner scanner(memory, image, slide, encodedIMPs, localReport);
    auto status = scanner.run();
    if (!status) {
        encodedIMPs.clear();
        if (report != nullptr) *report = {};
        return status;
    }
    if (report != nullptr) *report = localReport;
    return core::Status::ok();
}

core::Status ObjC32MetadataScanner::collectMethods(
    const GuestAddressSpace& memory,
    const loader::ImageInfo& image,
    int64_t slide,
    std::vector<ObjC32MethodMetadata>& methods,
    ObjC32MetadataReport* report,
    ImportedClassNameResolver importedClassName) {
    methods.clear();
    std::vector<uint32_t> imps;
    ObjC32MetadataReport localReport;
    Scanner scanner(memory, image, slide, imps, localReport, &methods,
                    std::move(importedClassName));
    auto status = scanner.run();
    if (!status) {
        methods.clear();
        if (report != nullptr) *report = {};
        return status;
    }
    if (report != nullptr) *report = localReport;
    return core::Status::ok();
}

}  // namespace mosaic::legacy32
