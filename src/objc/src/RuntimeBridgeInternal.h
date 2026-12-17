#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(__APPLE__)
#include <objc/runtime.h>
#else
using SEL = void*;
#endif

#include <mosaic/core/Status.h>
#include <mosaic/loader/MappedImage.h>

namespace mosaic::objc::detail {

inline constexpr uint32_t kMethodEntrySizeMask = 0x0000fffcU;
inline constexpr uint32_t kSmallMethodListFlag = 0x80000000U;
inline constexpr uint32_t kDirectSelectorFlag = 0x40000000U;
inline constexpr uint64_t kClassDataPointerMask = 0x00007ffffffffff8ULL;
inline constexpr size_t kClassObjectSize = 40;
inline constexpr size_t kClassSuperclassOffset = 8;
inline constexpr size_t kClassDataOffset = 32;
inline constexpr size_t kClassROSize = 72;
inline constexpr size_t kClassRONameOffset = 24;
inline constexpr size_t kClassROMethodsOffset = 32;
inline constexpr size_t kClassROIvarsOffset = 48;

struct MethodDescriptor {
    SEL selector = nullptr;
    std::string types;
    uint64_t implementation = 0;
};

struct IvarLayoutDescriptor {
    uint64_t offsetAddress = 0;
    uint32_t alignment = 1;
    uint32_t offset = 0;
    uint32_t size = 0;
    std::string name;
    std::string type;
};

struct ClassDescriptor {
    uint64_t address = 0;
    uint64_t metaClassAddress = 0;
    uint64_t superclass = 0;
    uint64_t classROAddress = 0;
    std::string name;
    std::vector<uint64_t> protocols;
    std::vector<MethodDescriptor> instanceMethods;
    std::vector<MethodDescriptor> classMethods;
    std::vector<IvarLayoutDescriptor> ivarLayout;
    size_t methodCount = 0;
    size_t ivarCount = 0;
    uint32_t instanceStart = 0;
    uint32_t instanceSize = 0;
    uint64_t loadImplementation = 0;
};

struct CategoryDescriptor {
    uint64_t address = 0;
    uint64_t targetClass = 0;
    std::string name;
    std::vector<MethodDescriptor> instanceMethods;
    std::vector<MethodDescriptor> classMethods;
    uint64_t protocolList = 0;
    std::vector<uint64_t> protocols;
};

SEL registerSelectorName(std::string_view name);
void rememberSelector(SEL selector);
bool isRegisteredSelector(SEL selector);
const char* selectorName(SEL selector);

struct ProtocolDescriptor {
    uint64_t address = 0;
    std::string name;
    uint64_t adoptedProtocolList = 0;
    std::vector<uint64_t> adoptedProtocols;
    std::vector<MethodDescriptor> requiredInstanceMethods;
    std::vector<MethodDescriptor> requiredClassMethods;
    std::vector<MethodDescriptor> optionalInstanceMethods;
    std::vector<MethodDescriptor> optionalClassMethods;
};

uint32_t readLittle32(std::span<const uint8_t> bytes, size_t offset);
uint64_t readLittle64(std::span<const uint8_t> bytes, size_t offset);
void writeLittle64(std::span<uint8_t> bytes, size_t offset, uint64_t value);
core::Status runtimeOffset(const loader::MappedImage& image, uint64_t address, uint64_t size,
                           size_t& out, std::string_view description);
core::Status guestString(const loader::MappedImage& image, uint64_t address, std::string& out,
                         std::string_view description);
core::Status parsePointerList(const loader::MappedImage& image, uint64_t listAddress,
                              std::vector<uint64_t>& out, std::string_view description);
core::Status collectClasses(const loader::MappedImage& image, std::vector<ClassDescriptor>& out);
core::Status collectProtocols(const loader::MappedImage& image, std::vector<ProtocolDescriptor>& out);
core::Status collectCategories(const loader::MappedImage& image, std::vector<CategoryDescriptor>& out);

}  // namespace mosaic::objc::detail
